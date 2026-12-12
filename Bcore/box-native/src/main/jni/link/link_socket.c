// AF_UNIX / SOCK_SEQPACKET 传输层的实现。
//
// 线程模型：
//   * 每条连接一个读线程（pthread，detached）。它独占 fd 的读方向，负责收消息、
//     分发、回包，并在断开时唤醒所有等待中的请求方；
//   * 写方向由 conn->write_mutex 串行化；
//   * 同步请求 = 挂一个 Pending 到连接上 → 写请求 → 在 condition_variable 上等；
//     读线程收到匹配 requestId 的回复时填结果并唤醒。
//
// 这样一条连接上可以同时有「别人发来的请求」和「自己发出的请求」，不会互相卡住。
//
// C: 本文件同时承载 link.h 里声明的线格式编解码（box_wire_*）与两个定长字符串拷贝
//    助手、两个结构体零值初始化。旧实现里它们是 class Wire { ... } 的 header-only
//    成员（每个 TU 各编译一份、符号是弱的），C 化后 link.h 只留声明，实现必须落在
//    一个两端都会编译的 TU 上 —— 宿主 libbmlink.so 与访客 libvmpreload.so 都编
//    link_socket.c（见两处 CMakeLists），放这里不会缺符号。

#include "link/link.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "log.h"

// ------------------------------------------------------------------
// 定长字符串拷贝 / 结构体零值初始化（link.h 合约，两端各编译一份）
// ------------------------------------------------------------------

void box_link_copy_truncated_span(char *destination, size_t size, const char *source,
                                 size_t source_length) {
    if (destination == NULL || size == 0) {
        return;
    }
    if (source == NULL) {
        destination[0] = '\0';
        return;
    }
    size_t length = source_length;
    if (length >= size) {
        length = size - 1;
    }
    memcpy(destination, source, length);
    destination[length] = '\0';
}

void box_link_copy_truncated(char *destination, size_t size, const char *source) {
    if (source == NULL) {
        box_link_copy_truncated_span(destination, size, NULL, 0);
        return;
    }
    box_link_copy_truncated_span(destination, size, source, strlen(source));
}

// C: 旧实现靠结构体的默认成员初值（parentVpid = kRootParentVpid，其余为 0/空串）；
//    C 没有默认成员初值，改由这两个 *_init() 提供，取值与旧默认值逐字段一致。
void box_link_client_info_init(box_link_client_info_t *info) {
    if (info == NULL) {
        return;
    }
    memset(info, 0, sizeof(*info));
    info->parent_vpid = BOX_LINK_ROOT_PARENT_VPID;
}

void box_link_remote_config_init(box_link_remote_config_t *config) {
    if (config == NULL) {
        return;
    }
    memset(config, 0, sizeof(*config));
}

// ------------------------------------------------------------------
// 线格式编解码（小端定长 / 长度前缀）
// ------------------------------------------------------------------

void box_wire_writer_init(box_wire_writer_t *writer) {
    if (writer == NULL) {
        return;
    }
    writer->buffer.data = NULL;
    writer->buffer.size = 0;
    writer->buffer.capacity = 0;
    writer->buffer.failed = false;
}

void box_wire_writer_free(box_wire_writer_t *writer) {
    if (writer == NULL) {
        return;
    }
    box_buf_free(&writer->buffer);
}

void box_wire_write_i32(box_wire_writer_t *writer, int32_t value) {
    if (writer == NULL) {
        return;
    }
    const uint32_t bits = (uint32_t)value;
    const uint8_t raw[4] = {
            (uint8_t)(bits & 0xFF),
            (uint8_t)((bits >> 8) & 0xFF),
            (uint8_t)((bits >> 16) & 0xFF),
            (uint8_t)((bits >> 24) & 0xFF),
    };
    (void)box_buf_append(&writer->buffer, raw, sizeof(raw));
}

// NULL 写成 -1，读侧还原成空串。
void box_wire_write_string(box_wire_writer_t *writer, const char *value) {
    if (writer == NULL) {
        return;
    }
    if (value == NULL) {
        box_wire_write_i32(writer, -1);
        return;
    }
    box_wire_write_string_span(writer, value, strlen(value));
}

void box_wire_write_string_span(box_wire_writer_t *writer, const char *value, size_t length) {
    if (writer == NULL) {
        return;
    }
    box_wire_write_i32(writer, (int32_t)length);
    // C: 旧实现的 vector::insert(value, value + length) 在 value 为 NULL 时是 UB；
    //    C 版遇到 NULL 只写长度、不写内容（读侧按截断处理），不影响正常路径。
    if (value != NULL && length > 0) {
        (void)box_buf_append(&writer->buffer, value, length);
    }
}

void box_wire_write_strings(box_wire_writer_t *writer, const box_name_list_t *values) {
    if (writer == NULL) {
        return;
    }
    const size_t count = values == NULL ? 0 : values->count;
    box_wire_write_i32(writer, (int32_t)count);
    for (size_t i = 0; i < count; ++i) {
        const char *value = box_name_list_at(values, i);
        if (value == NULL) {
            box_wire_write_i32(writer, -1);
            continue;
        }
        box_wire_write_string_span(writer, value, strlen(value));
    }
}

void box_wire_write_bytes(box_wire_writer_t *writer, const uint8_t *data, size_t size) {
    if (writer == NULL) {
        return;
    }
    box_wire_write_i32(writer, (int32_t)size);
    if (data != NULL && size > 0) {
        (void)box_buf_append(&writer->buffer, data, size);
    }
}

void box_wire_write_buf(box_wire_writer_t *writer, const box_buf_t *value) {
    if (writer == NULL) {
        return;
    }
    const uint8_t *data = value != NULL ? value->data : NULL;
    const size_t size = value != NULL ? value->size : 0;
    box_wire_write_bytes(writer, data, size);
}

void box_wire_write_client_info(box_wire_writer_t *writer,
                                const box_link_client_info_t *info) {
    if (writer == NULL || info == NULL) {
        return;
    }
    box_wire_write_i32(writer, info->pid);
    box_wire_write_i32(writer, info->vpid);
    box_wire_write_i32(writer, info->parent_vpid);
    box_wire_write_i32(writer, info->vuid);
    box_wire_write_i32(writer, info->user_id);
    box_wire_write_string(writer, info->package_name);
    box_wire_write_string(writer, info->process_name);
}

void box_wire_write_remote_config(box_wire_writer_t *writer,
                                  const box_link_remote_config_t *config) {
    if (writer == NULL || config == NULL) {
        return;
    }
    box_wire_write_i32(writer, config->user_id);
    box_wire_write_i32(writer, config->vpid);
    box_wire_write_string(writer, config->package_name);
    box_wire_write_string(writer, config->internal_prefix);
    box_wire_write_string(writer, config->external_prefix);
    box_wire_write_string(writer, config->host_package);
}

// 先写 presence 掩码，只写带标志的表：没有标志 = 这一桶保持调用方当前值，有标志
// 且为空 = 显式清空。两者必须能区分，否则一次「只下发隐藏名单」会把对端的自身库表
// / shim 表清空，PLT 腿随即开始给自己打补丁。
void box_wire_write_library_sets(box_wire_writer_t *writer,
                                 const box_config_library_sets_t *sets) {
    if (writer == NULL) {
        return;
    }
    int32_t mask = 0;
    if (sets != NULL) {
        if (sets->has_hidden) {
            mask |= BOX_LINK_LIBRARY_SET_HIDDEN;
        }
        if (sets->has_self) {
            mask |= BOX_LINK_LIBRARY_SET_SELF;
        }
        if (sets->has_shim) {
            mask |= BOX_LINK_LIBRARY_SET_SHIM;
        }
        if (sets->has_directories) {
            mask |= BOX_LINK_LIBRARY_SET_DIRECTORIES;
        }
    }
    box_wire_write_i32(writer, mask);
    if (sets == NULL) {
        return;
    }
    if (sets->has_hidden) {
        box_wire_write_strings(writer, &sets->hidden);
    }
    if (sets->has_self) {
        box_wire_write_strings(writer, &sets->self);
    }
    if (sets->has_shim) {
        box_wire_write_strings(writer, &sets->shim);
    }
    if (sets->has_directories) {
        box_wire_write_strings(writer, &sets->directories);
    }
}

// SOCK_SEQPACKET 自带消息边界，不需要总长度字段。
void box_wire_write_code(box_wire_writer_t *writer, uint32_t value) {
    box_wire_write_i32(writer, (int32_t)value);
}

box_buf_t *box_wire_writer_data(box_wire_writer_t *writer) {
    return writer != NULL ? &writer->buffer : NULL;
}

void box_wire_reader_init(box_wire_reader_t *reader, const uint8_t *data, size_t size) {
    if (reader == NULL) {
        return;
    }
    reader->data = data;
    reader->size = size;
    reader->position = 0;
    reader->ok = true;
}

bool box_wire_reader_ok(const box_wire_reader_t *reader) {
    return reader != NULL && reader->ok;
}

// C: 旧实现取 data_ + position_ 作空区间的指针；data 为 NULL 时 C 里那是指针算术
//    UB，这里退化到一个静态零字节（调用方只在 length > 0 时解引用）。
static const uint8_t k_wire_empty_byte = 0;

static bool wire_fail(box_wire_reader_t *reader) {
    reader->ok = false;
    return false;
}

static bool wire_take(box_wire_reader_t *reader, size_t length, const uint8_t **out) {
    if (reader == NULL || out == NULL) {
        return false;
    }
    if (!reader->ok) {
        return false;
    }
    if (length == 0) {
        *out = reader->data != NULL ? reader->data + reader->position : &k_wire_empty_byte;
        return true;
    }
    if (reader->position + length > reader->size) {
        return wire_fail(reader);
    }
    *out = reader->data + reader->position;
    reader->position += length;
    return true;
}

bool box_wire_read_i32(box_wire_reader_t *reader, int32_t *out) {
    const uint8_t *raw = NULL;
    if (out == NULL || !wire_take(reader, 4, &raw)) {
        return false;
    }
    const uint32_t bits = (uint32_t)raw[0] | ((uint32_t)raw[1] << 8) |
                          ((uint32_t)raw[2] << 16) | ((uint32_t)raw[3] << 24);
    *out = (int32_t)bits;
    return true;
}

// 读进定长缓冲（等价于旧的 string_into）：超长截断，不失败。
bool box_wire_read_string_into(box_wire_reader_t *reader, char *out, size_t capacity) {
    box_buf_t value = BOX_BUF_INIT;
    if (out == NULL) {
        return wire_fail(reader);
    }
    if (!box_wire_read_string(reader, &value, BOX_LINK_MAX_WIRE_STRING)) {
        box_buf_free(&value);
        return false;
    }
    box_link_copy_truncated(out, capacity, box_buf_cstr(&value));
    box_buf_free(&value);
    return true;
}

// 读进可增长缓冲（等价于旧的 string(std::string*)）：超长失败。
bool box_wire_read_string(box_wire_reader_t *reader, box_buf_t *out, size_t capacity) {
    int32_t length = 0;
    if (out == NULL || !box_wire_read_i32(reader, &length)) {
        return false;
    }
    box_buf_reset(out);
    if (length < 0) {
        // NULL：读侧还原成空串。
        return true;
    }
    if ((size_t)length > capacity) {
        return wire_fail(reader);
    }
    const uint8_t *raw = NULL;
    if (!wire_take(reader, (size_t)length, &raw)) {
        return false;
    }
    if (length > 0 && !box_buf_append(out, raw, (size_t)length)) {
        return false;
    }
    return true;
}

bool box_wire_read_strings(box_wire_reader_t *reader, box_name_list_t *out, size_t max_count,
                           size_t max_length) {
    int32_t count = 0;
    if (out == NULL || !box_wire_read_i32(reader, &count)) {
        return false;
    }
    if (count < 0) {
        box_name_list_clear(out);
        return true;
    }
    if ((size_t)count > max_count) {
        return wire_fail(reader);
    }
    // C: 旧实现是 vector<std::string> 按需增长；C 版按线格式上限一次性分配。
    //    item_capacity 取 max_length + 1：box_name_list 的 item_capacity 含结尾 '\0'，
    //    而旧 Reader::string() 的 capacity 参数只约束长度本身（等于 capacity 合法），
    //    两者要等价就必须留出那一个字节。
    if (!box_name_list_acquire(out, max_count, max_length + 1)) {
        return wire_fail(reader);
    }
    box_name_list_clear(out);
    for (int32_t i = 0; i < count; ++i) {
        box_buf_t element = BOX_BUF_INIT;
        if (!box_wire_read_string(reader, &element, max_length)) {
            box_buf_free(&element);
            return false;
        }
        const char *text = box_buf_cstr(&element);
        const bool pushed = box_name_list_push(out, text);
        box_buf_free(&element);
        if (!pushed) {
            return wire_fail(reader);
        }
    }
    return true;
}

bool box_wire_read_bytes(box_wire_reader_t *reader, box_buf_t *out, size_t max_size) {
    int32_t length = 0;
    if (out == NULL || !box_wire_read_i32(reader, &length)) {
        return false;
    }
    if (length <= 0) {
        // C: 与旧实现完全一致 —— 0 与负数都算「空」，负数还要求解析器本身没坏。
        box_buf_reset(out);
        return length == 0 || box_wire_reader_ok(reader);
    }
    if ((size_t)length > max_size) {
        return wire_fail(reader);
    }
    const uint8_t *raw = NULL;
    if (!wire_take(reader, (size_t)length, &raw)) {
        return false;
    }
    box_buf_reset(out);
    return box_buf_append(out, raw, (size_t)length);
}

bool box_wire_read_client_info(box_wire_reader_t *reader, box_link_client_info_t *info) {
    if (info == NULL) {
        return wire_fail(reader);
    }
    return box_wire_read_i32(reader, &info->pid) && box_wire_read_i32(reader, &info->vpid) &&
           box_wire_read_i32(reader, &info->parent_vpid) &&
           box_wire_read_i32(reader, &info->vuid) && box_wire_read_i32(reader, &info->user_id) &&
           box_wire_read_string_into(reader, info->package_name, sizeof(info->package_name)) &&
           box_wire_read_string_into(reader, info->process_name, sizeof(info->process_name));
}

bool box_wire_read_remote_config(box_wire_reader_t *reader,
                                 box_link_remote_config_t *config) {
    if (config == NULL) {
        return wire_fail(reader);
    }
    return box_wire_read_i32(reader, &config->user_id) &&
           box_wire_read_i32(reader, &config->vpid) &&
           box_wire_read_string_into(reader, config->package_name,
                                     sizeof(config->package_name)) &&
           box_wire_read_string_into(reader, config->internal_prefix,
                                     sizeof(config->internal_prefix)) &&
           box_wire_read_string_into(reader, config->external_prefix,
                                     sizeof(config->external_prefix)) &&
           box_wire_read_string_into(reader, config->host_package,
                                     sizeof(config->host_package));
}

// 与 box_wire_write_library_sets 严格对称。任一表超限立即失败（不截断）。
bool box_wire_read_library_sets(box_wire_reader_t *reader, box_config_library_sets_t *sets) {
    if (sets == NULL) {
        return wire_fail(reader);
    }
    int32_t mask = 0;
    if (!box_wire_read_i32(reader, &mask)) {
        return false;
    }
    // 收到就代表「显式整份替换」，哪怕是空表。
    sets->has_hidden = (mask & BOX_LINK_LIBRARY_SET_HIDDEN) != 0;
    sets->has_self = (mask & BOX_LINK_LIBRARY_SET_SELF) != 0;
    sets->has_shim = (mask & BOX_LINK_LIBRARY_SET_SHIM) != 0;
    sets->has_directories = (mask & BOX_LINK_LIBRARY_SET_DIRECTORIES) != 0;

    if ((sets->has_hidden &&
         !box_wire_read_strings(reader, &sets->hidden, BOX_LINK_MAX_HIDDEN_LIBRARIES,
                                BOX_LINK_MAX_LIBRARY_NAME)) ||
        (sets->has_self &&
         !box_wire_read_strings(reader, &sets->self, BOX_LINK_MAX_HIDDEN_LIBRARIES,
                                BOX_LINK_MAX_LIBRARY_NAME)) ||
        (sets->has_shim &&
         !box_wire_read_strings(reader, &sets->shim, BOX_LINK_MAX_HIDDEN_LIBRARIES,
                                BOX_LINK_MAX_LIBRARY_NAME)) ||
        (sets->has_directories &&
         !box_wire_read_strings(reader, &sets->directories, BOX_LINK_MAX_OWNED_DIRECTORIES,
                                BOX_LINK_MAX_DIRECTORY_LENGTH))) {
        return wire_fail(reader);
    }
    return box_wire_reader_ok(reader);
}

bool box_wire_read_code(box_wire_reader_t *reader, uint32_t *out) {
    int32_t value = 0;
    if (out == NULL || !box_wire_read_i32(reader, &value)) {
        return false;
    }
    *out = (uint32_t)value;
    return true;
}

// ------------------------------------------------------------------
// 传输层内部
// ------------------------------------------------------------------

// 单条消息的上限。SOCK_SEQPACKET 是「一条消息一个包」，收小缓冲区会把包截断
// （MSG_TRUNC），所以读缓冲必须不小于协议允许的最大消息。
static const size_t k_max_message = BOX_LINK_MAX_PAYLOAD + 4096;

// 抽象命名空间地址前缀。抽象地址不落文件系统，进程退出自动消失，不需要清理，
// 也不会被别的应用看见（同 uid 才连得上，由内核强制）。
static const char *const k_address_prefix = "blackbox.link.";

static const int32_t k_header_size = 8; // code + requestId

// 一个等待中的同步请求。放在请求方栈上，注册进连接后由读线程完成。
typedef struct link_pending {
    int32_t id;
    bool done;
    bool ok;
    box_buf_t body;
} link_pending_t;

typedef struct link_connection {
    int fd;
    int32_t peer_pid;
    int32_t peer_uid;
    box_link_dispatch_t dispatch;
    // 连接断开时的回调（服务端用它清理注册表）。只在服务端设置。
    box_link_peer_gone_t gone;

    pthread_mutex_t write_mutex;
    // 保护 closed / pending / next_id
    pthread_mutex_t mutex;
    pthread_cond_t cv;
    link_pending_t **pending;
    size_t pending_count;
    size_t pending_capacity;
    int32_t next_id;
    bool closed;

    // 引用计数：同一个连接同时被「持有它的容器」和「读线程」引用。少了它就有 UAF ——
    // 读线程可能正停在 poll(conn->fd) 上，下一次迭代就会读已释放的内存；服务端摘表
    // 时同理。
    _Atomic int32_t refs;
} link_connection_t;

static void link_connection_destroy(link_connection_t *conn);

static void retain_connection(link_connection_t *conn) {
    if (conn != NULL) {
        atomic_fetch_add_explicit(&conn->refs, 1, memory_order_relaxed);
    }
}

static void release_connection(link_connection_t *conn) {
    if (conn != NULL && atomic_fetch_sub_explicit(&conn->refs, 1, memory_order_acq_rel) == 1) {
        link_connection_destroy(conn);
    }
}

// 全局容器一律 heap-new 且不析构：本库会被 LD_PRELOAD 进访客进程，静态析构器在
// fork 出来的子进程里重复执行会踩 bionic 的 FORTIFY（见 preload.c 的同类注释）。

static int64_t now_ms(void) {
    struct timespec ts;
    memset(&ts, 0, sizeof(ts));
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

// C: 旧实现把「毫秒数 → 绝对超时」交给 std::condition_variable::wait_for；C 里必须
//    自己算 abstime，而且 cond 变量用 CLOCK_MONOTONIC（见 link_connection_create），
//    否则相对/绝对时钟基准不一致会算出离谱的等待时长。
static void make_abs_timeout(struct timespec *out, int64_t remaining_ms) {
    struct timespec base;
    clock_gettime(CLOCK_MONOTONIC, &base);
    int64_t seconds = remaining_ms / 1000;
    int64_t nanos = (remaining_ms % 1000) * 1000000;
    out->tv_sec = base.tv_sec + (time_t)seconds;
    out->tv_nsec = base.tv_nsec + (long)nanos;
    if (out->tv_nsec >= 1000000000L) {
        out->tv_nsec -= 1000000000L;
        out->tv_sec += 1;
    }
}

static link_connection_t *link_connection_create(void) {
    link_connection_t *conn = (link_connection_t *)calloc(1, sizeof(link_connection_t));
    if (conn == NULL) {
        return NULL;
    }
    conn->fd = -1;
    conn->peer_pid = -1;
    conn->peer_uid = -1;
    conn->dispatch = NULL;
    conn->gone = NULL;
    conn->pending = NULL;
    conn->pending_count = 0;
    conn->pending_capacity = 0;
    conn->next_id = 1;
    conn->closed = false;
    atomic_store_explicit(&conn->refs, 1, memory_order_relaxed);
    pthread_mutex_init(&conn->write_mutex, NULL);
    pthread_mutex_init(&conn->mutex, NULL);
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_cond_init(&conn->cv, &attr);
    pthread_condattr_destroy(&attr);
    return conn;
}

static void link_connection_destroy(link_connection_t *conn) {
    if (conn->fd >= 0) {
        close(conn->fd);
        conn->fd = -1;
    }
    free(conn->pending);
    conn->pending = NULL;
    conn->pending_count = 0;
    conn->pending_capacity = 0;
    // C: 旧实现由 ~Connection 隐式析构两个 mutex 与一个 condition_variable；C 里
    //    显式销毁（此时已无人引用这张连接）。
    pthread_cond_destroy(&conn->cv);
    pthread_mutex_destroy(&conn->mutex);
    pthread_mutex_destroy(&conn->write_mutex);
    free(conn);
}

// 组装抽象命名空间地址。返回 addrlen；失败返回 0。
static socklen_t make_address(int32_t uid, struct sockaddr_un *addr) {
    char name[64];
    const int length = snprintf(name, sizeof(name), "%s%d", k_address_prefix, uid);
    if (length <= 0 || (size_t)length >= sizeof(name)) {
        return 0;
    }
    memset(addr, 0, sizeof(*addr));
    addr->sun_family = AF_UNIX;
    // 抽象命名空间：sun_path[0] == '\0'，其后是名字本体（不含结尾 0）。
    addr->sun_path[0] = '\0';
    memcpy(addr->sun_path + 1, name, (size_t)length);
    return (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + length);
}

static int create_socket(int type) {
    // SOCK_CLOEXEC：exec 出来的子孙进程绝不能继承这条连接（否则服务端会一直认为
    // 原进程还活着）。
    const int fd = socket(AF_UNIX, type | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return -1;
    }
    // 防止对端不读导致写操作永久阻塞；MSG_NOSIGNAL 防止 SIGPIPE。
    struct timeval timeout;
    memset(&timeout, 0, sizeof(timeout));
    timeout.tv_sec = 0;
    timeout.tv_usec = 800 * 1000;
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    return fd;
}

// 写一条完整消息。attach_fd >= 0 时用 SCM_RIGHTS 把该 fd 一并交给对端（共享内存
// 数据面用它上报自己的发送区）。
//
// SOCK_SEQPACKET 是「一条消息一个包」，sendmsg 要么整条送出要么报错，不存在短写，
// 所以不需要循环。
static bool write_all(int fd, const uint8_t *data, size_t size, int attach_fd) {
    struct iovec iov;
    memset(&iov, 0, sizeof(iov));
    iov.iov_base = (void *)(uintptr_t)data;
    iov.iov_len = size;

    // 控制缓冲即使不用也要按 CMSG_SPACE 对齐，这是 sendmsg 的要求。
    char control[CMSG_SPACE(sizeof(int))];
    memset(control, 0, sizeof(control));

    struct msghdr message;
    memset(&message, 0, sizeof(message));
    message.msg_iov = &iov;
    message.msg_iovlen = 1;
    if (attach_fd >= 0) {
        message.msg_control = control;
        message.msg_controllen = sizeof(control);
        struct cmsghdr *cmsg = CMSG_FIRSTHDR(&message);
        cmsg->cmsg_level = SOL_SOCKET;
        cmsg->cmsg_type = SCM_RIGHTS;
        cmsg->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(cmsg), &attach_fd, sizeof(int));
    }

    while (true) {
        const ssize_t result = sendmsg(fd, &message, MSG_NOSIGNAL);
        if (result < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        return (size_t)result == size;
    }
}

// C: 旧实现返回 std::vector<uint8_t>；C 版写进调用方提供的 box_buf_t（调用方负责
//    free）。返回值只用于诊断，失败时 out 保持 failed，写消息时会被当成失败处理。
static void build_message(uint32_t code, int32_t request_id, const uint8_t *body,
                          size_t body_size, box_buf_t *out) {
    box_buf_reset(out);
    box_wire_writer_t header;
    box_wire_writer_init(&header);
    box_wire_write_code(&header, code);
    box_wire_write_i32(&header, request_id);
    box_buf_t *head = box_wire_writer_data(&header);
    if (!box_buf_append(out, head->data, head->size) ||
        (body_size > 0 && !box_buf_append(out, body, body_size))) {
        out->failed = true;
    }
    box_wire_writer_free(&header);
}

static bool pending_push_locked(link_connection_t *conn, link_pending_t *pending) {
    if (conn->pending_count == conn->pending_capacity) {
        const size_t next = conn->pending_capacity == 0 ? 8 : conn->pending_capacity * 2;
        link_pending_t **slots =
                (link_pending_t **)realloc(conn->pending, next * sizeof(*slots));
        if (slots == NULL) {
            LOGW("link-sock: out of memory growing the pending list");
            return false;
        }
        conn->pending = slots;
        conn->pending_capacity = next;
    }
    conn->pending[conn->pending_count++] = pending;
    return true;
}

static void pending_remove_locked(link_connection_t *conn, link_pending_t *pending) {
    for (size_t i = 0; i < conn->pending_count; ++i) {
        if (conn->pending[i] != pending) {
            continue;
        }
        if (i + 1 < conn->pending_count) {
            memmove(conn->pending + i, conn->pending + i + 1,
                    (conn->pending_count - i - 1) * sizeof(*conn->pending));
        }
        --conn->pending_count;
        return;
    }
}

// 完成一个等待中的请求（读线程调用）。
static void complete_locked(link_connection_t *conn, int32_t request_id, const uint8_t *body,
                            size_t size) {
    for (size_t i = 0; i < conn->pending_count; ++i) {
        link_pending_t *pending = conn->pending[i];
        if (pending->id != request_id) {
            continue;
        }
        box_buf_reset(&pending->body);
        if (size > 0) {
            (void)box_buf_append(&pending->body, body, size);
        }
        pending->ok = true;
        pending->done = true;
        pending_remove_locked(conn, pending);
        pthread_cond_broadcast(&conn->cv);
        return;
    }
    // 无人认领的回复：广播（单向下发）的应答就是这种情况，直接丢弃。
}

static void fail_all_locked(link_connection_t *conn) {
    for (size_t i = 0; i < conn->pending_count; ++i) {
        conn->pending[i]->done = true;
        conn->pending[i]->ok = false;
    }
    conn->pending_count = 0;
    pthread_cond_broadcast(&conn->cv);
}

static void close_connection(link_connection_t *conn);

// 读线程主体：收消息 → 回复 / 分发。
static void *read_loop(void *argument) {
    link_connection_t *conn = (link_connection_t *)argument;
    uint8_t *buffer = (uint8_t *)malloc(k_max_message);
    if (buffer == NULL) {
        LOGW("link-sock: unable to allocate the reader buffer");
        goto finish;
    }

    while (true) {
        pthread_mutex_lock(&conn->mutex);
        if (conn->closed) {
            pthread_mutex_unlock(&conn->mutex);
            break;
        }
        pthread_mutex_unlock(&conn->mutex);

        struct pollfd pfd;
        memset(&pfd, 0, sizeof(pfd));
        pfd.fd = conn->fd;
        pfd.events = POLLIN;
        const int ready = poll(&pfd, 1, 500);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (ready == 0) {
            continue;
        }

        struct iovec iov;
        memset(&iov, 0, sizeof(iov));
        iov.iov_base = buffer;
        iov.iov_len = k_max_message;
        // 控制缓冲用来接收 SCM_RIGHTS 附带的 fd（共享内存数据面）。对齐必须用
        // CMSG_SPACE，不能直接用 sizeof。
        char control[CMSG_SPACE(sizeof(int))];
        memset(control, 0, sizeof(control));
        struct msghdr message;
        memset(&message, 0, sizeof(message));
        message.msg_iov = &iov;
        message.msg_iovlen = 1;
        message.msg_control = control;
        message.msg_controllen = sizeof(control);

        const ssize_t size = recvmsg(conn->fd, &message, 0);
        if (size < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (size == 0) {
            break; // 对端关闭
        }
        if ((message.msg_flags & MSG_TRUNC) != 0) {
            LOGW("link-sock: dropped a truncated message (%zd bytes) from pid %d", size,
                 conn->peer_pid);
            continue;
        }
        if ((size_t)size < (size_t)k_header_size) {
            continue;
        }

        box_wire_reader_t reader;
        box_wire_reader_init(&reader, buffer, (size_t)size);
        uint32_t code = 0;
        int32_t request_id = 0;
        if (!box_wire_read_code(&reader, &code) || !box_wire_read_i32(&reader, &request_id)) {
            continue;
        }

        // 取出 SCM_RIGHTS 附带的 fd（没有则为 -1）。所有权在这里转交给后续逻辑：
        // 回复消息不会带 fd，收到就直接关掉。
        int attached_fd = -1;
        for (struct cmsghdr *cmsg = CMSG_FIRSTHDR(&message); cmsg != NULL;
             cmsg = CMSG_NXTHDR(&message, cmsg)) {
            if (cmsg->cmsg_level != SOL_SOCKET || cmsg->cmsg_type != SCM_RIGHTS) {
                continue;
            }
            if (cmsg->cmsg_len < CMSG_LEN(sizeof(int))) {
                continue;
            }
            int received = -1;
            memcpy(&received, CMSG_DATA(cmsg), sizeof(int));
            if (received >= 0) {
                // exec 出去的子孙不该继承这些 fd（共享内存映射本身已经绑在当前进程的
                // 地址空间里）。
                fcntl(received, F_SETFD, FD_CLOEXEC);
                attached_fd = received;
            }
            break;
        }

        if (code == BOX_LINK_SOCK_REPLY_CODE) {
            if (attached_fd >= 0) {
                close(attached_fd);
            }
            pthread_mutex_lock(&conn->mutex);
            complete_locked(conn, request_id, buffer + k_header_size,
                            (size_t)size - (size_t)k_header_size);
            pthread_mutex_unlock(&conn->mutex);
            continue;
        }

        // 对端发来的请求。dispatch 在读线程里执行：实现必须快、不可阻塞（要阻塞的
        // 事情自己丢到别的线程，例如自杀请求）。
        box_buf_t reply = BOX_BUF_INIT;
        box_link_dispatch_t handler = conn->dispatch;
        const bool handled =
                handler != NULL &&
                handler(conn->peer_pid, code, buffer + k_header_size,
                        (size_t)size - (size_t)k_header_size, attached_fd, &reply);
        if (!handled) {
            // 回调没接管 fd（返回 false 或者压根没有回调）时由本层关闭。
            if (attached_fd >= 0) {
                close(attached_fd);
            }
            box_buf_reset(&reply);
            box_wire_writer_t error;
            box_wire_writer_init(&error);
            box_wire_write_i32(&error, BOX_LINK_ERR_REMOTE);
            box_buf_t *payload = box_wire_writer_data(&error);
            box_buf_reset(&reply);
            if (payload->size > 0) {
                (void)box_buf_append(&reply, payload->data, payload->size);
            }
            box_wire_writer_free(&error);
        }

        {
            pthread_mutex_lock(&conn->write_mutex);
            if (conn->closed) {
                pthread_mutex_unlock(&conn->write_mutex);
                box_buf_free(&reply);
                break;
            }
            box_buf_t out = BOX_BUF_INIT;
            build_message(BOX_LINK_SOCK_REPLY_CODE, request_id, reply.data, reply.size, &out);
            const bool written = write_all(conn->fd, out.data, out.size, -1);
            box_buf_free(&out);
            pthread_mutex_unlock(&conn->write_mutex);
            box_buf_free(&reply);
            if (!written) {
                break;
            }
        }
    }

finish:
    free(buffer);
    close_connection(conn);
    // 读线程持有的那份引用在这里归还（start_reader 里 retain 的那次）。
    release_connection(conn);
    return NULL;
}

static void close_connection(link_connection_t *conn) {
    pthread_mutex_lock(&conn->mutex);
    if (conn->closed) {
        pthread_mutex_unlock(&conn->mutex);
        return;
    }
    conn->closed = true;
    fail_all_locked(conn);
    pthread_mutex_unlock(&conn->mutex);

    if (conn->fd >= 0) {
        close(conn->fd);
        conn->fd = -1;
    }
    // 回调在锁外执行：服务端的清理逻辑要拿注册表的锁。
    box_link_peer_gone_t gone = conn->gone;
    if (gone != NULL) {
        gone(conn->peer_pid);
    }
}

static bool start_reader(link_connection_t *conn) {
    pthread_t thread;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    // 读线程可能要在进程退出时被直接带走，detach 比 join 简单。
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    // 收消息要等对端写，不需要大栈；访客进程的栈很金贵。
    pthread_attr_setstacksize(&attr, 128 * 1024);
    // 读线程自己持一份引用，读到结束才 release —— 否则持有方先析构连接就会让读线程
    // 踩空。
    retain_connection(conn);
    const int result = pthread_create(&thread, &attr, &read_loop, conn);
    pthread_attr_destroy(&attr);
    if (result != 0) {
        release_connection(conn);
        LOGW("link-sock: unable to create the reader thread (%d)", result);
        return false;
    }
    return true;
}

static bool request(link_connection_t *conn, uint32_t code, const uint8_t *body,
                    size_t body_size, box_buf_t *reply, int timeout_ms, int attach_fd) {
    link_pending_t pending;
    memset(&pending, 0, sizeof(pending));

    pthread_mutex_lock(&conn->mutex);
    if (conn->closed) {
        pthread_mutex_unlock(&conn->mutex);
        return false;
    }
    pending.id = conn->next_id++;
    if (conn->next_id <= 0) {
        conn->next_id = 1; // 溢出后回绕，reuse 的 id 不会与在途冲突
    }
    if (!pending_push_locked(conn, &pending)) {
        pthread_mutex_unlock(&conn->mutex);
        return false;
    }
    pthread_mutex_unlock(&conn->mutex);

    box_buf_t message = BOX_BUF_INIT;
    build_message(code, pending.id, body, body_size, &message);
    bool sent = false;
    pthread_mutex_lock(&conn->write_mutex);
    if (!conn->closed) {
        sent = write_all(conn->fd, message.data, message.size, attach_fd);
    }
    pthread_mutex_unlock(&conn->write_mutex);
    box_buf_free(&message);

    if (!sent) {
        pthread_mutex_lock(&conn->mutex);
        pending_remove_locked(conn, &pending);
        pthread_mutex_unlock(&conn->mutex);
        box_buf_free(&pending.body);
        return false;
    }

    const int64_t deadline = now_ms() + (timeout_ms > 0 ? timeout_ms : 800);
    bool timed_out = false;
    pthread_mutex_lock(&conn->mutex);
    while (!pending.done) {
        const int64_t remaining = deadline - now_ms();
        if (remaining <= 0) {
            pending_remove_locked(conn, &pending);
            timed_out = true;
            break;
        }
        struct timespec abstime;
        make_abs_timeout(&abstime, remaining);
        pthread_cond_timedwait(&conn->cv, &conn->mutex, &abstime);
    }
    const bool ok = pending.done && pending.ok;
    pthread_mutex_unlock(&conn->mutex);

    if (timed_out) {
        LOGW("link-sock: request %u to pid %d timed out", code, conn->peer_pid);
        box_buf_free(&pending.body);
        return false;
    }
    if (!ok) {
        box_buf_free(&pending.body);
        return false;
    }
    if (reply != NULL) {
        box_buf_move(reply, &pending.body);
    } else {
        box_buf_free(&pending.body);
    }
    return true;
}

// ------------------------------------------------------------------
// 客户端
// ------------------------------------------------------------------

typedef struct link_client_state {
    pthread_mutex_t mutex;
    pthread_cond_t cv;
    link_connection_t *connection;

    // 本进程的身份。seed.vpid 是注册时唯一要上报的东西；其余字段由 service 按 vpid
    // 下发后回填（见 on_registered）。每次再调 client_start 都会用新种子合并进来，
    // 并以新 vpid 重新注册。
    box_link_client_info_t seed;

    // 注册时上报的 vpid 是「父进程的 vpid」还是「本进程自己的 vpid」。isChild == 1
    // 时 service 会为这个进程新分配一个 vpid 并登记子孙记录。
    bool report_as_child;

    box_link_dispatch_t dispatch;
    box_link_registered_t on_registered;
    bool running;
    bool connected;
    // 首次 clientconfig 已下发（on_registered 执行完毕）。preload 的 link 模块靠它
    // 阻塞等待。
    bool first_config_ready;
    // 身份被补全后置位：连接线程看到它就用新身份重新注册一次。
    bool renegotiate;
    bool thread_started;
    pthread_t thread;
    // 由 atfork 的 child handler 置位：fork 出来的子进程先用一小段时间让
    // 「fork + exec」的常规路径走完 —— 那种子进程马上就要被 exec 覆盖，先连一次
    // 服务端再断开会留下一条没意义的注册/注销记录。
    bool forked;
} link_client_state_t;

// 用原子指针而不是函数内 static：fork 出来的子进程会继承一个「线程已经不存在、但
// thread_started 仍为 true」的状态（fork 只复制调用线程），必须能在子进程里整体换掉
// 这个对象。
//
// C: 旧实现是 heap-new 的 std::atomic<ClientState*>*；C 里用文件作用域的 _Atomic
//    指针（常量初始化、无析构器），语义相同。
static _Atomic(link_client_state_t *) g_client_state_slot = NULL;

// 当前 ClientState 属于哪个 pid。
static _Atomic int32_t g_client_state_pid = 0;

// fork 之后第一次访问时用来串行化「重建状态」的一次性标记。
static _Atomic int32_t g_client_state_reset_pid = 0;

// atfork 是否已经注册。
static _Atomic bool g_atfork_registered = false;

static bool start_client_thread(link_client_state_t *state);

// C: 旧实现是 new ClientState()（成员有默认初值）；C 里 calloc + 显式初始化，
//    seed 的 parent_vpid 仍按旧默认值 -1（见 box_link_client_info_init）。
static link_client_state_t *client_state_create(void) {
    link_client_state_t *state = (link_client_state_t *)calloc(1, sizeof(link_client_state_t));
    if (state == NULL) {
        return NULL;
    }
    pthread_mutex_init(&state->mutex, NULL);
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_cond_init(&state->cv, &attr);
    pthread_condattr_destroy(&attr);
    box_link_client_info_init(&state->seed);
    state->thread = (pthread_t)0;
    return state;
}

static void client_state_destroy(link_client_state_t *state) {
    if (state == NULL) {
        return;
    }
    pthread_cond_destroy(&state->cv);
    pthread_mutex_destroy(&state->mutex);
    free(state);
}

// fork 之后第一次访问时调用：换一份干净的 ClientState 并（如果父进程本来就在跑）
// 重新起一个连接线程。
//
// 这里绝不能去 lock 旧状态的互斥锁 —— fork 只复制调用线程，旧锁可能正是被那个已经
// 消失的线程持有的，一 lock 就永久卡死。
static void reset_client_state_after_fork(int32_t pid) {
    int32_t previous = atomic_load_explicit(&g_client_state_reset_pid, memory_order_acquire);
    if (previous == pid) {
        return;
    }
    if (!atomic_compare_exchange_strong_explicit(&g_client_state_reset_pid, &previous, pid,
                                                memory_order_acq_rel, memory_order_acquire)) {
        // 别的线程正在做同一件事，等它完成。
        while (atomic_load_explicit(&g_client_state_reset_pid, memory_order_acquire) != pid) {
            sched_yield();
        }
        return;
    }

    link_client_state_t *fresh = client_state_create();
    link_client_state_t *old = atomic_load_explicit(&g_client_state_slot, memory_order_acquire);
    if (fresh == NULL) {
        LOGW("link-sock: out of memory rebuilding the client state after fork");
        return;
    }
    if (old != NULL) {
        // 只做无锁的字段拷贝：这些都是 fork 之前写好的普通值。
        fresh->seed = old->seed;
        // 父进程的身份里带着父进程的 pid；子进程必须换成自己的，否则服务端会把它当成
        // 父进程的重复注册。
        fresh->seed.pid = pid;
        // fork 出来的子进程没有自己的 vpid：它继承来的那个是父进程的，必须让 service
        // 为它新分配一个。
        fresh->report_as_child = true;
        fresh->dispatch = old->dispatch;
        fresh->on_registered = old->on_registered;
        fresh->running = old->running;
        // 子进程要自己重连、等新的一次注册回包，不能沿用父进程的"已就绪"。
        fresh->first_config_ready = false;
        link_connection_t *inherited = old->connection;
        if (inherited != NULL && inherited->fd >= 0) {
            // 继承来的 fd 还连着服务端，而服务端把这条连接记在父进程的 pid 上。子进程
            // 必须自己重连，先把这个 fd 关掉（对象本身是父进程的，这里只关 fd，不
            // release 引用）。
            close(inherited->fd);
            inherited->fd = -1;
        }
    }
    atomic_store_explicit(&g_client_state_slot, fresh, memory_order_release);
    atomic_store_explicit(&g_client_state_pid, pid, memory_order_release);

    if (fresh->running) {
        (void)start_client_thread(fresh);
    }
}

static link_client_state_t *client_state(void) {
    const int32_t pid = (int32_t)getpid();
    if (atomic_load_explicit(&g_client_state_pid, memory_order_acquire) != pid) {
        reset_client_state_after_fork(pid);
    }
    link_client_state_t *state =
            atomic_load_explicit(&g_client_state_slot, memory_order_acquire);
    if (state == NULL) {
        link_client_state_t *fresh = client_state_create();
        if (fresh == NULL) {
            return NULL;
        }
        link_client_state_t *expected = NULL;
        if (!atomic_compare_exchange_strong_explicit(&g_client_state_slot, &expected, fresh,
                                                    memory_order_acq_rel,
                                                    memory_order_acquire)) {
            client_state_destroy(fresh);
            state = atomic_load_explicit(&g_client_state_slot, memory_order_acquire);
        } else {
            state = fresh;
        }
    }
    return state;
}

// 建立一条连接（阻塞，带超时）。成功返回已连上的 Connection（refs=1，调用方拥有
// 这一份引用）。
static link_connection_t *client_connect(int32_t uid, int timeout_ms) {
    struct sockaddr_un address;
    memset(&address, 0, sizeof(address));
    const socklen_t address_length = make_address(uid, &address);
    if (address_length == 0) {
        return NULL;
    }

    const int fd = create_socket(SOCK_SEQPACKET);
    if (fd < 0) {
        return NULL;
    }

    // 非阻塞 connect + poll，才能在服务端不存在时快速失败而不是等几十秒。
    const int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    const int result = connect(fd, (struct sockaddr *)&address, address_length);
    if (result < 0 && errno == EINPROGRESS) {
        struct pollfd pfd;
        memset(&pfd, 0, sizeof(pfd));
        pfd.fd = fd;
        pfd.events = POLLOUT;
        const int ready = poll(&pfd, 1, timeout_ms);
        if (ready <= 0) {
            close(fd);
            return NULL;
        }
        int error = 0;
        socklen_t length = sizeof(error);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) != 0 || error != 0) {
            close(fd);
            return NULL;
        }
    } else if (result < 0) {
        close(fd);
        return NULL;
    }
    fcntl(fd, F_SETFL, flags);

    link_connection_t *conn = link_connection_create();
    if (conn == NULL) {
        close(fd);
        return NULL;
    }
    conn->fd = fd;
    conn->peer_pid = (int32_t)getpid(); // 服务端视角的对端就是本进程，这里只做日志用
    return conn;
}

// 注册结果：除了成功/失败，还要区分「这个进程不属于任何虚拟应用」—— 那种情况下
// 重试永远不会成功。
typedef enum link_register_result {
    LINK_REGISTER_OK,
    LINK_REGISTER_REJECTED, // 服务端拒绝（非本应用的进程）：不再重试
    LINK_REGISTER_FAILED,   // 网络/协议层失败：可以重连重试
} link_register_result_t;

// 连接后立刻注册，顺便把 service 按 vpid 发放的 clientconfig 拿回来。
//
// 只上报 (vpid, isChild)：service 用它查出 ProcessRecord，回包带上完整身份
// （ClientInfo）与运行期配置（RemoteConfig）。isChild == 1 表示上报的是父进程的
// vpid，service 会为本进程分配一个新的 vpid 并在回包里带回来。两个字段都无效的
// 进程（宿主辅助进程）会被拒绝。
static link_register_result_t client_register(link_connection_t *conn,
                                              const box_link_client_info_t *seed,
                                              bool report_as_child,
                                              box_link_client_info_t *identity,
                                              box_link_remote_config_t *config,
                                              box_config_library_sets_t *sets) {
    box_wire_writer_t writer;
    box_wire_writer_init(&writer);
    box_wire_write_i32(&writer, BOX_LINK_PROTOCOL_VERSION);
    box_wire_write_i32(&writer, seed->vpid);
    box_wire_write_i32(&writer, report_as_child ? 1 : 0);

    box_buf_t request_body = BOX_BUF_INIT;
    box_buf_t *wire = box_wire_writer_data(&writer);
    if (wire->size > 0) {
        (void)box_buf_append(&request_body, wire->data, wire->size);
    }
    box_wire_writer_free(&writer);

    box_buf_t reply = BOX_BUF_INIT;
    if (!request(conn, BOX_LINK_SOCK_REGISTER, request_body.data, request_body.size, &reply, 800,
                 -1)) {
        box_buf_free(&request_body);
        box_buf_free(&reply);
        return LINK_REGISTER_FAILED;
    }
    box_buf_free(&request_body);

    box_wire_reader_t reader;
    box_wire_reader_init(&reader, reply.data, reply.size);
    int32_t result = BOX_LINK_ERR_REMOTE;
    if (!box_wire_read_i32(&reader, &result)) {
        box_buf_free(&reply);
        return LINK_REGISTER_FAILED;
    }
    if (result == BOX_LINK_ERR_PERMISSION) {
        // service 认不出这个 vpid 属于哪个虚拟应用。可能是普通系统进程，也可能是
        // service 的解析器还没装好 —— 由调用方决定是放弃还是放慢重试。
        box_buf_free(&reply);
        return LINK_REGISTER_REJECTED;
    }
    if (result != BOX_LINK_OK) {
        LOGW("link-sock: registration rejected (result=%d)", result);
        box_buf_free(&reply);
        return LINK_REGISTER_FAILED;
    }

    // 回包：ClientInfo（解析好的身份）+ hasSets + RemoteConfig（clientconfig）
    // + [框架名单四份表]。服务端在注册回包里一次给全，省掉额外的拉取往返。
    box_link_client_info_t loaded_info;
    box_link_client_info_init(&loaded_info);
    int32_t has_sets = 0;
    box_link_remote_config_t loaded_config;
    box_link_remote_config_init(&loaded_config);
    if (!box_wire_read_client_info(&reader, &loaded_info) ||
        !box_wire_read_i32(&reader, &has_sets) ||
        !box_wire_read_remote_config(&reader, &loaded_config)) {
        box_buf_free(&reply);
        return LINK_REGISTER_FAILED;
    }
    box_config_library_sets_t loaded_sets;
    box_config_library_sets_init(&loaded_sets);
    if (has_sets != 0 && !box_wire_read_library_sets(&reader, &loaded_sets)) {
        box_config_library_sets_free(&loaded_sets);
        box_buf_free(&reply);
        return LINK_REGISTER_FAILED;
    }
    box_buf_free(&reply);

    if (sets != NULL) {
        // C: 旧实现是 *sets = loaded_sets（深拷贝）；这里直接把 loaded_sets 交给
        //    调用方（先释放调用方原有的四份表，再把局部结构体清空，避免双重释放）。
        box_config_library_sets_free(sets);
        *sets = loaded_sets;
        memset(&loaded_sets, 0, sizeof(loaded_sets));
    } else {
        box_config_library_sets_free(&loaded_sets);
    }
    if (identity != NULL) {
        *identity = loaded_info;
    }
    if (config != NULL) {
        *config = loaded_config;
    }
    return LINK_REGISTER_OK;
}

// 客户端后台线程：连不上就退避重试，连上之后守着同一条连接直到断开。
static void *client_loop(void *argument) {
    link_client_state_t *state = (link_client_state_t *)argument;
    int backoff_ms = 200;

    pthread_mutex_lock(&state->mutex);
    if (state->forked) {
        state->forked = false;
        pthread_mutex_unlock(&state->mutex);
        // fork + exec 是绝对主流：子进程通常在微秒级就 exec 掉了。先等一下，免得
        // 给一个马上要消失的 pid 注册再注销。
        usleep(150 * 1000);
    } else {
        pthread_mutex_unlock(&state->mutex);
    }

    while (true) {
        pthread_mutex_lock(&state->mutex);
        if (!state->running) {
            pthread_mutex_unlock(&state->mutex);
            break;
        }
        pthread_mutex_unlock(&state->mutex);

        const int32_t uid = (int32_t)getuid();
        link_connection_t *conn = client_connect(uid, 300);
        if (conn == NULL) {
            // 服务端还没起来（或者这不是虚拟进程）：退避后重试。
            for (int slept = 0; slept < backoff_ms; slept += 50) {
                pthread_mutex_lock(&state->mutex);
                if (!state->running) {
                    pthread_mutex_unlock(&state->mutex);
                    return NULL;
                }
                pthread_mutex_unlock(&state->mutex);
                usleep(50 * 1000);
            }
            backoff_ms = backoff_ms * 2 < 5000 ? backoff_ms * 2 : 5000;
            continue;
        }

        // 注意这里**不**重置 backoff_ms：注册失败会走下面的退避分支，如果每次重连都
        // 把它打回 200ms，退避就退化了（等价于固定 200ms 忙轮询）。真正的重置放在
        // 注册成功之后。
        pthread_mutex_lock(&state->mutex);
        conn->dispatch = state->dispatch;
        pthread_mutex_unlock(&state->mutex);

        box_link_client_info_t seed;
        bool report_as_child = false;
        pthread_mutex_lock(&state->mutex);
        seed = state->seed;
        report_as_child = state->report_as_child;
        pthread_mutex_unlock(&state->mutex);

        // 读线程必须在注册**之前**起来：client_register 是一次同步请求，回包要由读
        // 线程交给 request() 的 Pending 才会返回。曾经把 start_reader 放在注册成功
        // 之后，结果注册回包永远没人读，每次都在 800ms 后超时，然后重连、再超时，
        // 无限循环。
        if (!start_reader(conn)) {
            close_connection(conn);
            release_connection(conn);
            continue;
        }

        box_link_client_info_t identity;
        box_link_client_info_init(&identity);
        box_link_remote_config_t config;
        box_link_remote_config_init(&config);
        box_config_library_sets_t sets;
        box_config_library_sets_init(&sets);
        const link_register_result_t registered =
                client_register(conn, &seed, report_as_child, &identity, &config, &sets);
        if (registered != LINK_REGISTER_OK) {
            // 被拒或网络/协议失败：一律放慢重试，不永久放弃。
            //
            // link 现在是必须组件，而引导面只有一个 vpid —— 带 BOX_VPID 的进程一定是
            // 虚拟进程，被拒基本只可能是时序问题（:black 的 Java 解析器还没装好 /
            // ProcessRecord 尚未登记 / service 正在重启）。永久放弃会让这个进程再也
            // 拿不到 clientconfig。preload 侧另有 client_wait_for_first_config 的超时
            // 兜底，后台线程可以在那之后继续重试。
            box_config_library_sets_free(&sets);
            close_connection(conn);
            release_connection(conn);
            // 退避从短到长：被拒往往是「ProcessRecord 还没登记」这种毫秒级窗口，固定
            // 等 2s 会让冷启动的第一个 clientconfig 白等好几秒（preload 侧只阻塞
            // 3000ms，一次 2s 的退避就吃掉大半预算）。上限保持 2s，长期失败时不会变成
            // 忙轮询。
            usleep(backoff_ms * 1000);
            backoff_ms = backoff_ms * 2 < 2000 ? backoff_ms * 2 : 2000;
            continue;
        }
        // 注册成功：退避归零，下一次失败重新从 200ms 起步。
        backoff_ms = 200;

        pthread_mutex_lock(&state->mutex);
        // 所有权移交给 state，之后由 state->connection 负责 release。
        state->connected = true;
        state->connection = conn;
        // 回包里的 vpid 已经是本进程自己的了（子孙进程的 vpid 由 service 在这一轮
        // 注册里新分配），之后的重连都按「自己的 vpid」上报。
        state->report_as_child = false;
        state->seed.vpid = identity.vpid;
        state->seed.parent_vpid = identity.parent_vpid;
        pthread_mutex_unlock(&state->mutex);
        conn = NULL;
        pthread_cond_broadcast(&state->cv);

        box_link_registered_t on_registered = state->on_registered;
        if (on_registered != NULL) {
            // 回调在后台线程执行：实现只做发布式写入（换快照指针），不阻塞。
            on_registered(&identity, &config, &sets);
        }
        pthread_mutex_lock(&state->mutex);
        // 配置已经应用完，叫醒在 preload 里阻塞等待 clientconfig 的线程。
        state->first_config_ready = true;
        pthread_mutex_unlock(&state->mutex);
        pthread_cond_broadcast(&state->cv);

        // 守着这条连接直到读线程把它标记为 closed（或者身份被补全）。
        //
        // C: 旧实现靠 lock_guard 的作用域在 break 时自动解锁；C 里每个出口都显式
        //    unlock（内层循环用 break 退出，锁在每个分支内成对释放）。
        while (true) {
            usleep(100 * 1000);
            pthread_mutex_lock(&state->mutex);
            if (!state->running) {
                if (state->connection != NULL) {
                    close_connection(state->connection);
                    release_connection(state->connection);
                    state->connection = NULL;
                }
                state->connected = false;
                pthread_mutex_unlock(&state->mutex);
                box_config_library_sets_free(&sets);
                return NULL;
            }
            if (state->renegotiate) {
                // 身份补全了：断开这条"匿名"连接，用新身份重新注册。
                state->renegotiate = false;
                if (state->connection != NULL) {
                    close_connection(state->connection);
                    release_connection(state->connection);
                    state->connection = NULL;
                }
                pthread_mutex_unlock(&state->mutex);
                break;
            }
            if (state->connection == NULL || state->connection->closed) {
                pthread_mutex_unlock(&state->mutex);
                break;
            }
            pthread_mutex_unlock(&state->mutex);
        }

        pthread_mutex_lock(&state->mutex);
        state->connected = false;
        if (state->connection != NULL) {
            // 读线程可能已经自己关了（closed），close_connection 幂等。
            close_connection(state->connection);
            release_connection(state->connection);
            state->connection = NULL;
        }
        pthread_mutex_unlock(&state->mutex);
        box_config_library_sets_free(&sets);
        // 断开后重连：服务端可能重启了。
        usleep(200 * 1000);
    }

    pthread_mutex_lock(&state->mutex);
    state->connected = false;
    if (state->connection != NULL) {
        close_connection(state->connection);
        release_connection(state->connection);
        state->connection = NULL;
    }
    pthread_mutex_unlock(&state->mutex);
    return NULL;
}

// ------------------------------------------------------------------
// 服务端
// ------------------------------------------------------------------

typedef struct link_peer {
    link_connection_t *connection;
} link_peer_t;

typedef struct link_server_state {
    pthread_mutex_t mutex;
    int listen_fd;
    int32_t uid;
    box_link_dispatch_t dispatch;
    box_link_peer_gone_t gone;
    bool running;
    bool thread_started;
    pthread_t thread;
    link_peer_t **peers;
    size_t peer_count;
    size_t peer_capacity;
} link_server_state_t;

// C: 旧实现是函数内 static ServerState*（heap-new 且永不析构）；C 里用文件作用域
//    的静态对象 + 一次性初始化（pthread_once）—— 同样没有析构器，语义一致。
static link_server_state_t g_server_state;
static pthread_once_t g_server_state_once = PTHREAD_ONCE_INIT;

static void link_server_state_init(void) {
    pthread_mutex_init(&g_server_state.mutex, NULL);
    g_server_state.listen_fd = -1;
    g_server_state.uid = -1;
    g_server_state.dispatch = NULL;
    g_server_state.gone = NULL;
    g_server_state.running = false;
    g_server_state.thread_started = false;
    g_server_state.thread = (pthread_t)0;
    g_server_state.peers = NULL;
    g_server_state.peer_count = 0;
    g_server_state.peer_capacity = 0;
}

static link_server_state_t *server_state(void) {
    pthread_once(&g_server_state_once, &link_server_state_init);
    return &g_server_state;
}

static bool peer_credentials(int fd, int32_t *pid, int32_t *uid) {
    struct ucred credentials;
    memset(&credentials, 0, sizeof(credentials));
    socklen_t length = sizeof(credentials);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &credentials, &length) != 0) {
        return false;
    }
    if (pid != NULL) {
        *pid = credentials.pid;
    }
    if (uid != NULL) {
        *uid = (int32_t)credentials.uid;
    }
    return true;
}

static bool peer_push_locked(link_server_state_t *state, link_peer_t *peer) {
    if (state->peer_count == state->peer_capacity) {
        const size_t next = state->peer_capacity == 0 ? 8 : state->peer_capacity * 2;
        link_peer_t **slots = (link_peer_t **)realloc(state->peers, next * sizeof(*slots));
        if (slots == NULL) {
            LOGW("link-sock: out of memory growing the peer list");
            return false;
        }
        state->peers = slots;
        state->peer_capacity = next;
    }
    state->peers[state->peer_count++] = peer;
    return true;
}

// 断开时把 Peer 从表里摘掉并回调。
static void server_peer_gone(int32_t pid) {
    link_server_state_t *state = server_state();
    box_link_peer_gone_t gone = NULL;
    pthread_mutex_lock(&state->mutex);
    for (size_t i = 0; i < state->peer_count; ++i) {
        link_peer_t *peer = state->peers[i];
        if (peer->connection == NULL || peer->connection->peer_pid != pid) {
            continue;
        }
        // 容器持有的那份引用在这里归还；读线程另有自己的一份。
        link_connection_t *connection = peer->connection;
        peer->connection = NULL;
        if (i + 1 < state->peer_count) {
            memmove(state->peers + i, state->peers + i + 1,
                    (state->peer_count - i - 1) * sizeof(*state->peers));
        }
        --state->peer_count;
        free(peer);
        release_connection(connection);
        break;
    }
    gone = state->gone;
    pthread_mutex_unlock(&state->mutex);
    if (gone != NULL) {
        gone(pid);
    }
}

static void *accept_loop(void *argument) {
    link_server_state_t *state = (link_server_state_t *)argument;
    while (true) {
        int listen_fd = -1;
        pthread_mutex_lock(&state->mutex);
        if (!state->running) {
            pthread_mutex_unlock(&state->mutex);
            break;
        }
        listen_fd = state->listen_fd;
        pthread_mutex_unlock(&state->mutex);
        if (listen_fd < 0) {
            break;
        }

        struct pollfd pfd;
        memset(&pfd, 0, sizeof(pfd));
        pfd.fd = listen_fd;
        pfd.events = POLLIN;
        const int ready = poll(&pfd, 1, 500);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (ready == 0) {
            continue;
        }

        const int fd = accept4(listen_fd, NULL, NULL, SOCK_CLOEXEC);
        if (fd < 0) {
            if (errno == EINTR || errno == EAGAIN) {
                continue;
            }
            break;
        }

        struct timeval timeout;
        memset(&timeout, 0, sizeof(timeout));
        timeout.tv_sec = 0;
        timeout.tv_usec = 800 * 1000;
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));

        int32_t peer_pid = -1;
        int32_t peer_uid = -1;
        if (!peer_credentials(fd, &peer_pid, &peer_uid)) {
            close(fd);
            continue;
        }
        if (peer_uid != state->uid) {
            // 同 uid 是内核强制的；这里再挡一次，防止将来监听地址被人猜中。
            LOGW("link-sock: rejected a connection from uid %d", peer_uid);
            close(fd);
            continue;
        }

        link_peer_t *peer = (link_peer_t *)calloc(1, sizeof(link_peer_t));
        link_connection_t *connection = link_connection_create();
        if (peer == NULL || connection == NULL) {
            free(peer);
            if (connection != NULL) {
                release_connection(connection);
            }
            close(fd);
            continue;
        }
        peer->connection = connection;
        connection->fd = fd;
        connection->peer_pid = peer_pid;
        connection->peer_uid = peer_uid;
        connection->dispatch = state->dispatch;
        connection->gone = &server_peer_gone;

        pthread_mutex_lock(&state->mutex);
        const bool pushed = peer_push_locked(state, peer);
        pthread_mutex_unlock(&state->mutex);
        if (!pushed) {
            free(peer);
            release_connection(connection);
            close(fd);
            continue;
        }
        if (!start_reader(connection)) {
            // close_connection 会回调 server_peer_gone，而后者会摘表并归还容器那一份
            // 引用 —— 有可能正好把对象删掉。这里先借一份临时引用，保证调用期间对象
            // 还活着。
            retain_connection(connection);
            close_connection(connection);
            release_connection(connection);
        }
    }
    return NULL;
}

static bool start_client_thread(link_client_state_t *state) {
    pthread_mutex_lock(&state->mutex);
    if (state->thread_started) {
        pthread_mutex_unlock(&state->mutex);
        return true;
    }
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 256 * 1024);
    const int result = pthread_create(&state->thread, &attr, &client_loop, state);
    pthread_attr_destroy(&attr);
    if (result != 0) {
        LOGW("link-sock: unable to create the client thread (%d)", result);
        state->running = false;
        pthread_mutex_unlock(&state->mutex);
        return false;
    }
    state->thread_started = true;
    pthread_mutex_unlock(&state->mutex);
    return true;
}

// 返回的引用是**加过的**：调用方用完必须 release_connection。否则从「查表」到
// 「发请求」这段时间里对端断开、表被摘掉，指针就悬空了。
static link_connection_t *find_connection(int32_t pid) {
    link_server_state_t *state = server_state();
    link_connection_t *found = NULL;
    pthread_mutex_lock(&state->mutex);
    for (size_t i = 0; i < state->peer_count; ++i) {
        link_peer_t *peer = state->peers[i];
        if (peer->connection != NULL && peer->connection->peer_pid == pid &&
            !peer->connection->closed) {
            retain_connection(peer->connection);
            found = peer->connection;
            break;
        }
    }
    pthread_mutex_unlock(&state->mutex);
    return found;
}

// 字段级合并：新值"有效"才覆盖旧值。身份信息是分几次告知的（preload 阶段只知道
// pid，Java 起来之后才知道 vpid），直接赋值会把先前填好的字段冲成空。
static void merge_identity(box_link_client_info_t *destination,
                           const box_link_client_info_t *source) {
    if (source->pid > 0) {
        destination->pid = source->pid;
    }
    // vpid 允许是 0（第一个虚拟进程槽位），只有 -1（未知）才不覆盖。
    if (source->vpid >= 0) {
        destination->vpid = source->vpid;
    }
    // parentVpid 同理：-1 是「虚拟应用主进程」这个有意义的取值，所以只在来源明确
    // 给出一个非 -1 的父 vpid 时才覆盖。
    if (source->parent_vpid >= 0) {
        destination->parent_vpid = source->parent_vpid;
    }
    if (source->vuid > 0) {
        destination->vuid = source->vuid;
    }
    if (source->user_id != 0) {
        destination->user_id = source->user_id;
    }
    if (source->package_name[0] != '\0') {
        box_link_copy_truncated(destination->package_name, sizeof(destination->package_name),
                                source->package_name);
    }
    if (source->process_name[0] != '\0') {
        box_link_copy_truncated(destination->process_name, sizeof(destination->process_name),
                                source->process_name);
    }
}

// fork 之后在子进程里重建客户端状态并重新起连接线程。
//
// 为什么需要它：fork 只复制调用线程，后台连接线程在子进程里根本不存在；而
// ClientState 里的 thread_started 会原样继承成 true，于是子进程再调 client_start
// 会直接 return —— 那个进程永远注册不上。
//
// 必须用 pthread_atfork 而不是靠「下次调用时惰性重置」：fork 出的子进程可能再也不碰
// link 的任何接口，惰性重置永远等不到触发点。
//
// 这里不能碰旧锁（旧锁可能被已经消失的线程持有），所以只做 lock-free 的字段拷贝 +
// 换对象 + 起新线程。
static void on_fork_child(void) {
    const int32_t pid = (int32_t)getpid();
    link_client_state_t *old =
            atomic_load_explicit(&g_client_state_slot, memory_order_acquire);
    if (old == NULL) {
        return;
    }
    link_client_state_t *fresh = client_state_create();
    if (fresh == NULL) {
        return;
    }
    fresh->seed = old->seed;
    fresh->seed.pid = pid;
    fresh->dispatch = old->dispatch;
    fresh->on_registered = old->on_registered;
    fresh->running = old->running;
    fresh->forked = true;
    // 子进程要自己重连、等新的一次注册回包，不能沿用父进程的"已就绪"。
    fresh->first_config_ready = false;
    link_connection_t *inherited = old->connection;
    if (inherited != NULL && inherited->fd >= 0) {
        // 这条连接在服务端绑的是父进程的 pid，子进程必须自己重连。
        close(inherited->fd);
        inherited->fd = -1;
    }
    atomic_store_explicit(&g_client_state_slot, fresh, memory_order_release);
    atomic_store_explicit(&g_client_state_pid, pid, memory_order_release);
    if (fresh->running) {
        (void)start_client_thread(fresh);
    }
}

static void ensure_atfork_registered(void) {
    bool expected = false;
    if (!atomic_compare_exchange_strong_explicit(&g_atfork_registered, &expected, true,
                                                memory_order_acq_rel, memory_order_acquire)) {
        return;
    }
    // 只有 prepare/parent 为空、child 非空：不需要协调任何锁（我们本来就不锁旧状态）。
    pthread_atfork(NULL, NULL, &on_fork_child);
}

// 取当前连接的临时引用。调用方用完必须 release_connection：否则从「取连接」到
// 「发请求」这段窗口里连接被关闭，指针就悬空了。
static link_connection_t *current_connection(void) {
    link_client_state_t *state = client_state();
    if (state == NULL) {
        return NULL;
    }
    link_connection_t *connection = NULL;
    pthread_mutex_lock(&state->mutex);
    if (state->connection != NULL && !state->connection->closed) {
        retain_connection(state->connection);
        connection = state->connection;
    }
    pthread_mutex_unlock(&state->mutex);
    return connection;
}

// ----------------------------------------------------------------------
// 客户端公开接口
// ----------------------------------------------------------------------

bool box_link_client_start(const box_link_client_info_t *seed, bool report_as_child,
                          box_link_dispatch_t dispatch, box_link_registered_t on_registered) {
    ensure_atfork_registered();
    // client_state() 会先检查 pid：fork 出来的子进程在这里换成一份干净状态，并把父
    // 进程的连接线程重新起起来（否则子进程永远注册不上）。
    link_client_state_t *state = client_state();
    if (state == NULL) {
        LOGW("link-sock: unable to allocate the client state");
        return false;
    }
    bool bailed = false;
    pthread_mutex_lock(&state->mutex);
    const int32_t previous_vpid = state->seed.vpid;
    merge_identity(&state->seed, seed);
    // vpid 变了（例如 ART 进程在 VMCore.native_setVpid 之前是 -1，之后是真实
    // 槽位）：旧配置可能属于另一个虚拟应用，必须等按新 vpid 重新注册后才算就绪。
    if (state->seed.vpid != previous_vpid) {
        state->first_config_ready = false;
    }
    state->dispatch = dispatch;
    state->on_registered = on_registered;
    state->report_as_child = report_as_child;
    state->running = true;
    if (state->thread_started) {
        // 已经在跑：种子信息可能变了（例如 Java 侧刚补上了 vpid），让后台线程用
        // 新身份重新注册一次。
        if (state->connected) {
            state->renegotiate = true;
            pthread_cond_broadcast(&state->cv);
        }
        bailed = true;
    }
    pthread_mutex_unlock(&state->mutex);
    if (bailed) {
        return true;
    }

    return start_client_thread(state);
}

bool box_link_client_connected(void) {
    link_client_state_t *state = client_state();
    if (state == NULL) {
        return false;
    }
    bool connected = false;
    pthread_mutex_lock(&state->mutex);
    connected = state->connected && state->connection != NULL && !state->connection->closed;
    pthread_mutex_unlock(&state->mutex);
    return connected;
}

bool box_link_client_wait_for_first_config(int timeout_ms) {
    link_client_state_t *state = client_state();
    if (state == NULL) {
        return false;
    }
    bool ready = false;
    pthread_mutex_lock(&state->mutex);
    if (state->first_config_ready) {
        pthread_mutex_unlock(&state->mutex);
        return true;
    }
    if (timeout_ms <= 0) {
        pthread_mutex_unlock(&state->mutex);
        return false;
    }
    const int64_t deadline = now_ms() + timeout_ms;
    while (!state->first_config_ready) {
        const int64_t remaining = deadline - now_ms();
        if (remaining <= 0) {
            break;
        }
        struct timespec abstime;
        make_abs_timeout(&abstime, remaining);
        pthread_cond_timedwait(&state->cv, &state->mutex, &abstime);
    }
    ready = state->first_config_ready;
    pthread_mutex_unlock(&state->mutex);
    return ready;
}

bool box_link_client_request(uint32_t code, const uint8_t *body, size_t body_size,
                            box_buf_t *reply, int timeout_ms) {
    link_connection_t *connection = current_connection();
    if (connection == NULL) {
        return false;
    }
    const bool result = request(connection, code, body, body_size, reply, timeout_ms, -1);
    release_connection(connection);
    return result;
}

bool box_link_client_send_fd(uint32_t code, const uint8_t *body, size_t body_size, int fd,
                            box_buf_t *reply, int timeout_ms) {
    if (fd < 0) {
        return false;
    }
    link_connection_t *connection = current_connection();
    if (connection == NULL) {
        return false;
    }
    const bool result = request(connection, code, body, body_size, reply, timeout_ms, fd);
    release_connection(connection);
    return result;
}

// ----------------------------------------------------------------------
// 服务端公开接口
// ----------------------------------------------------------------------

bool box_link_server_start(uint32_t uid, box_link_dispatch_t dispatch) {
    link_server_state_t *state = server_state();
    pthread_mutex_lock(&state->mutex);
    if (state->listen_fd >= 0) {
        state->dispatch = dispatch;
        pthread_mutex_unlock(&state->mutex);
        return true;
    }
    if (dispatch == NULL) {
        pthread_mutex_unlock(&state->mutex);
        return false;
    }
    pthread_mutex_unlock(&state->mutex);

    struct sockaddr_un address;
    memset(&address, 0, sizeof(address));
    const socklen_t address_length = make_address((int32_t)uid, &address);
    if (address_length == 0) {
        return false;
    }

    const int fd = create_socket(SOCK_SEQPACKET);
    if (fd < 0) {
        LOGW("link-sock: unable to create the listening socket (%d)", errno);
        return false;
    }
    if (bind(fd, (struct sockaddr *)&address, address_length) != 0) {
        LOGW("link-sock: unable to bind the abstract address (%d)", errno);
        close(fd);
        return false;
    }
    if (listen(fd, 64) != 0) {
        LOGW("link-sock: unable to listen (%d)", errno);
        close(fd);
        return false;
    }

    pthread_mutex_lock(&state->mutex);
    state->listen_fd = fd;
    state->uid = (int32_t)uid;
    state->dispatch = dispatch;
    state->running = true;
    pthread_mutex_unlock(&state->mutex);

    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 128 * 1024);
    const int result = pthread_create(&state->thread, &attr, &accept_loop, state);
    pthread_attr_destroy(&attr);
    if (result != 0) {
        LOGW("link-sock: unable to create the accept thread (%d)", result);
        pthread_mutex_lock(&state->mutex);
        state->running = false;
        close(state->listen_fd);
        state->listen_fd = -1;
        pthread_mutex_unlock(&state->mutex);
        return false;
    }
    pthread_mutex_lock(&state->mutex);
    state->thread_started = true;
    pthread_mutex_unlock(&state->mutex);
    LOGI("link-sock: listening on the abstract namespace (uid=%u)", uid);
    return true;
}

void box_link_server_stop(void) {
    link_server_state_t *state = server_state();
    // C: 旧实现用 std::vector<Connection*> 攒下来在锁外逐个关闭；C 里用定长扩容数组
    //    （box_ptr_list_t），语义相同。
    box_ptr_list_t connections = BOX_PTR_LIST_INIT;
    pthread_mutex_lock(&state->mutex);
    state->running = false;
    if (state->listen_fd >= 0) {
        close(state->listen_fd);
        state->listen_fd = -1;
    }
    for (size_t i = 0; i < state->peer_count; ++i) {
        link_peer_t *peer = state->peers[i];
        if (peer->connection != NULL) {
            (void)box_ptr_list_push(&connections, peer->connection);
            peer->connection = NULL;
        }
        free(peer);
    }
    state->peer_count = 0;
    pthread_mutex_unlock(&state->mutex);

    for (size_t i = 0; i < connections.count; ++i) {
        link_connection_t *connection = (link_connection_t *)connections.items[i];
        close_connection(connection);
        release_connection(connection);
    }
    box_ptr_list_clear(&connections);
}

void box_link_server_set_peer_gone(box_link_peer_gone_t callback) {
    link_server_state_t *state = server_state();
    pthread_mutex_lock(&state->mutex);
    state->gone = callback;
    pthread_mutex_unlock(&state->mutex);
}

bool box_link_server_has_peer(int32_t pid) {
    link_connection_t *connection = find_connection(pid);
    if (connection == NULL) {
        return false;
    }
    release_connection(connection);
    return true;
}

bool box_link_server_request(int32_t pid, uint32_t code, const uint8_t *body, size_t body_size,
                            box_buf_t *reply, int timeout_ms) {
    link_connection_t *connection = find_connection(pid);
    if (connection == NULL) {
        return false;
    }
    const bool result = request(connection, code, body, body_size, reply, timeout_ms, -1);
    release_connection(connection);
    return result;
}

bool box_link_server_send_fd(int32_t pid, uint32_t code, const uint8_t *body, size_t body_size,
                            int fd, box_buf_t *reply, int timeout_ms) {
    if (fd < 0) {
        return false;
    }
    link_connection_t *connection = find_connection(pid);
    if (connection == NULL) {
        return false;
    }
    const bool result = request(connection, code, body, body_size, reply, timeout_ms, fd);
    release_connection(connection);
    return result;
}
