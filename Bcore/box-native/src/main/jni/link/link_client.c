// 子进程侧的 link 端点实现。
//
// 这里只保留 socket 一条路径：控制面（注册 / 配置 / 自杀 / 下发名单）与数据面
// （函数调用的大载荷走共享内存）都在 socket 层上。

#include "link/link.h"

#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <unistd.h>

#include "io/io.h"
#include "log.h"
#include "vm_vpid.h"

// preload 里 link 模块阻塞等待 clientconfig 的上限。service 正常会在一两个往返内
// 答复；超时只是兜底，绝不把进程永久卡在构造函数里。
static const int k_bootstrap_wait_ms = 3000;

// 本进程侧的状态。容器 heap-new 且不析构：本库会被 LD_PRELOAD 进访客进程，静态
// 析构器在 fork 出来的子进程里重复执行会踩 bionic 的 FORTIFY。
//
// C: 旧实现的 State 是带两个 std::mutex 成员的结构体；C 里换成 pthread_mutex_t，
//    同样用 malloc 出来且永不 free（理由见上）。

typedef struct link_client_local_state {
    pthread_mutex_t mutex;
    // 保护两块环形区：主动调用（写 outbox）与应答对端请求（也写 outbox）可能并发，
    // 读 inbox 同理。加锁顺序固定为 mutex → region_mutex。
    pthread_mutex_t region_mutex;
    box_link_client_info_t info;
    box_link_remote_config_t config;
    _Atomic int hidden_count;
    // 数据面：本进程的发送区（对端只读映射它）与对端的发送区。
    box_link_shm_region_t *outbox;
    box_link_shm_region_t *inbox;
} link_client_local_state_t;

// fork 之后子进程必须换一份干净的 State：父进程的 socket 连接在服务端绑的是父进程
// pid，子进程要用自己的身份重新连。用 pid 判断而不是 atfork —— 状态是纯数据（没有
// 后台线程持有它），惰性换掉就够了，而且这里绝不能 lock 旧状态的互斥锁（旧锁可能被
// 已经消失的线程持有）。
//
// C: 旧实现是函数内 static 的 std::atomic<State*>* / std::atomic<int32_t>*（heap-new）；
//    C 里用文件作用域的 _Atomic 变量（常量初始化、无析构器）。
static _Atomic(link_client_local_state_t *) g_state_slot = NULL;
static _Atomic int32_t g_state_pid = 0;

static link_client_local_state_t *local_state_create(void) {
    link_client_local_state_t *state =
            (link_client_local_state_t *)calloc(1, sizeof(link_client_local_state_t));
    if (state == NULL) {
        return NULL;
    }
    pthread_mutex_init(&state->mutex, NULL);
    pthread_mutex_init(&state->region_mutex, NULL);
    box_link_client_info_init(&state->info);
    box_link_remote_config_init(&state->config);
    atomic_store_explicit(&state->hidden_count, 0, memory_order_relaxed);
    state->outbox = NULL;
    state->inbox = NULL;
    return state;
}

static link_client_local_state_t *state(void) {
    const int32_t pid = (int32_t)getpid();
    if (atomic_load_explicit(&g_state_pid, memory_order_acquire) != pid) {
        link_client_local_state_t *old =
                atomic_load_explicit(&g_state_slot, memory_order_acquire);
        link_client_local_state_t *fresh = local_state_create();
        if (fresh == NULL) {
            LOGW("link: out of memory rebuilding the client state");
            return old;
        }
        if (old != NULL) {
            // 身份与配置是纯数据，可以继承；fork 出来的子进程和父进程运行同一个虚拟
            // 应用，目录前缀当然相同。pid 换成自己的。
            fresh->info = old->info;
            fresh->info.pid = pid;
            fresh->config = old->config;
            atomic_store_explicit(
                    &fresh->hidden_count,
                    atomic_load_explicit(&old->hidden_count, memory_order_acquire),
                    memory_order_release);
            // 共享内存区属于父进程的连接，映射本身可以继续读，但服务端不认识这个新
            // pid 的连接，注册时会重新协商，先丢掉。
        }
        atomic_store_explicit(&g_state_slot, fresh, memory_order_release);
        atomic_store_explicit(&g_state_pid, pid, memory_order_release);
    }
    return atomic_load_explicit(&g_state_slot, memory_order_acquire);
}

// ------------------------------------------------------------------
// 动作实现（协议无关，作用于本进程）
// ------------------------------------------------------------------

static void *quit_thread(void *argument) {
    (void)argument;
    // 先让回包写完再死：调用方（服务端）需要看到 kOk 才能区分"已受理"和"连接都没
    // 建立"。100ms 足够一次本地 unix socket 往返。
    usleep(100 * 1000);
    kill(getpid(), SIGKILL);
    return NULL;
}

static void schedule_quit(void) {
    pthread_t thread;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 64 * 1024);
    const int result = pthread_create(&thread, &attr, &quit_thread, NULL);
    pthread_attr_destroy(&attr);
    if (result != 0) {
        // 建不出线程就直接退，别把这个请求吞掉 —— 服务端以为已经杀了。
        _exit(0);
    }
}

static void apply_remote_config(const box_link_remote_config_t *config) {
    link_client_local_state_t *current = state();
    if (current != NULL) {
        pthread_mutex_lock(&current->mutex);
        current->config = *config;
        pthread_mutex_unlock(&current->mutex);
    }
    // io 重定向的配置项各自判一遍：服务端可能只填了其中一部分（例如还没解析出包名的
    // 早期阶段），空字段不能覆盖已有的好值。
    if (config->user_id >= 0) {
        box_io_set_redirect_user_id(config->user_id);
    }
    if (config->vpid >= 0) {
        box_io_set_vpid(config->vpid);
    }
    if (config->internal_prefix[0] != '\0') {
        box_io_set_internal_directory_prefix(config->internal_prefix);
    }
    if (config->external_prefix[0] != '\0') {
        box_io_set_external_directory_prefix(config->external_prefix);
    }
    if (config->host_package[0] != '\0') {
        box_io_set_host_package_name(config->host_package);
    }
    box_io_refresh_redirect_snapshot();
}

// 数据面请求：把载荷写进共享内存，socket 上只发一个引用。
//
// wire 格式（kSockInvoke 的 body）：i32 functionId, i32 useRegion,
//   useRegion==1 时 i32 length（载荷在发送方 outbox 里），否则 byte[] payload（内联）。
static bool invoke_with_region(link_client_local_state_t *current, int32_t function_id,
                               const uint8_t *data, size_t size, box_buf_t *reply) {
    box_wire_writer_t request_body;
    box_wire_writer_init(&request_body);
    box_buf_t inline_payload = BOX_BUF_INIT;
    bool used_region = false;

    if (size > BOX_LINK_INLINE_LIMIT && current->outbox != NULL) {
        pthread_mutex_lock(&current->region_mutex);
        used_region = box_link_shm_write_record(current->outbox, data, size);
        pthread_mutex_unlock(&current->region_mutex);
    }
    if (!used_region && data != NULL && size > 0) {
        if (size > BOX_LINK_MAX_PAYLOAD) {
            LOGW("link: payload of %zu bytes exceeds the limit (%zu)", size,
                 (size_t)BOX_LINK_MAX_PAYLOAD);
            box_wire_writer_free(&request_body);
            return false;
        }
        if (!box_buf_append(&inline_payload, data, size)) {
            box_wire_writer_free(&request_body);
            box_buf_free(&inline_payload);
            return false;
        }
    }

    box_wire_write_i32(&request_body, function_id);
    box_wire_write_i32(&request_body, used_region ? 1 : 0);
    if (used_region) {
        box_wire_write_i32(&request_body, (int32_t)size);
    } else {
        box_wire_write_buf(&request_body, &inline_payload);
    }
    box_buf_free(&inline_payload);

    box_buf_t reply_body = BOX_BUF_INIT;
    box_buf_t *body = box_wire_writer_data(&request_body);
    const bool delivered = box_link_client_request(BOX_LINK_SOCK_INVOKE, body->data, body->size,
                                                  &reply_body, 800);
    box_wire_writer_free(&request_body);
    if (!delivered) {
        box_buf_free(&reply_body);
        return false;
    }

    box_wire_reader_t reader;
    box_wire_reader_init(&reader, reply_body.data, reply_body.size);
    int32_t status = BOX_LINK_ERR_REMOTE;
    if (!box_wire_read_i32(&reader, &status) || status != BOX_LINK_OK) {
        box_buf_free(&reply_body);
        return false;
    }
    // 回包同样是「共享内存引用或内联」两种形态。
    int32_t reply_region = 0;
    if (!box_wire_read_i32(&reader, &reply_region)) {
        box_buf_free(&reply_body);
        return false;
    }
    box_buf_t payload = BOX_BUF_INIT;
    if (reply_region != 0) {
        int32_t length = 0;
        if (!box_wire_read_i32(&reader, &length) || length < 0 ||
            (size_t)length > BOX_LINK_MAX_PAYLOAD) {
            box_buf_free(&reply_body);
            return false;
        }
        bool matched = false;
        pthread_mutex_lock(&current->region_mutex);
        matched = box_link_shm_read_record(current->inbox, &payload) &&
                  payload.size == (size_t)length;
        pthread_mutex_unlock(&current->region_mutex);
        if (!matched) {
            // 共享内存里的记录与声明长度不一致：视为失败，让调用方重试。
            LOGW("link: the shared region record does not match the declared length");
            box_buf_free(&payload);
            box_buf_free(&reply_body);
            return false;
        }
    } else if (!box_wire_read_bytes(&reader, &payload, BOX_LINK_MAX_PAYLOAD)) {
        box_buf_free(&payload);
        box_buf_free(&reply_body);
        return false;
    }
    box_buf_free(&reply_body);
    if (reply != NULL) {
        box_buf_move(reply, &payload);
    } else {
        box_buf_free(&payload);
    }
    return true;
}

// ------------------------------------------------------------------
// socket 回调
// ------------------------------------------------------------------

static void on_registered(const box_link_client_info_t *info,
                          const box_link_remote_config_t *config,
                          const box_config_library_sets_t *sets) {
    // 服务端名单是权威值：先应用它（maps 立刻按它过滤），再应用配置。一次发布四份表：
    // 隐藏 / 自身 / shim / 自有目录。
    link_client_local_state_t *current = state();
    if (current == NULL) {
        return;
    }
    if (!box_config_library_sets_is_empty(sets)) {
        const size_t applied = box_link_set_library_sets(sets);
        atomic_store_explicit(&current->hidden_count, (int)applied, memory_order_release);
    }
    apply_remote_config(config);
    pthread_mutex_lock(&current->mutex);
    // service 按 vpid 解析出来的完整身份（vpid / parentVpid / vuid / userId /
    // packageName / processName）。pid 仍以本进程的为准。
    current->info = *info;
    current->info.pid = (int32_t)getpid();
    if (info->package_name[0] == '\0' && config->package_name[0] != '\0') {
        box_link_copy_truncated(current->info.package_name,
                                sizeof(current->info.package_name), config->package_name);
    }
    const int32_t log_pid = current->info.pid;
    const int32_t log_user_id = current->info.user_id;
    const int32_t log_vpid = current->info.vpid;
    const char *log_process =
            current->info.process_name[0] != '\0' ? current->info.process_name : "unknown";
    char log_process_copy[BOX_LINK_MAX_PROCESS_NAME];
    box_link_copy_truncated(log_process_copy, sizeof(log_process_copy), log_process);
    pthread_mutex_unlock(&current->mutex);
    LOGI("link: registered as pid=%d (%s, userId=%d, vpid=%d)", log_pid, log_process_copy,
         log_user_id, log_vpid);

    // 把自己的发送区交给服务端：之后服务端调本进程的函数时，大载荷就写进这块内存而
    // 不是塞进 socket 消息里。
    //
    // 放在注册成功之后（服务端要先认识这个 pid 才能挂上映射），但仍然在本线程 ——
    // 客户端循环线程，不是 socket 读线程，所以这里发同步请求是安全的（服务端在它自己
    // 的读线程里处理，回包由我们的读线程交回）。
    if (current->outbox != NULL) {
        box_buf_t reply = BOX_BUF_INIT;
        if (!box_link_client_send_fd(BOX_LINK_SOCK_ATTACH_REGION, NULL, 0,
                                     box_link_shm_fd_of(current->outbox), &reply, 800)) {
            // 不致命：数据面退回内联，控制面完全不受影响。
            LOGW("link: unable to hand the shared region to the service; "
                 "large payloads will be sent inline");
        }
        box_buf_free(&reply);
    }
}

// 处理附带 fd 的消息（kSockAttachRegion）：把对端的发送区映射成我们的 inbox。
static void adopt_region(link_client_local_state_t *current, int fd) {
    if (fd < 0) {
        return;
    }
    box_link_shm_region_t *region = box_link_shm_attach(fd); // attach 成功时会 close(fd)
    if (region == NULL) {
        close(fd);
        return;
    }
    box_link_shm_region_t *previous = NULL;
    pthread_mutex_lock(&current->mutex);
    previous = current->inbox;
    current->inbox = region;
    pthread_mutex_unlock(&current->mutex);
    // 旧映射在锁外销毁：destroy 只做 munmap，但没必要占着锁。
    box_link_shm_destroy(previous);
}

// C: 旧实现里 dispatch 用 `*reply = std::move(writer.data())`。C 版统一走
//    reply_finish()（把 writer 缓冲移交给调用方的 box_buf_t 再释放 writer）。
static void reply_finish(box_wire_writer_t *writer, box_buf_t *reply) {
    box_buf_t *data = box_wire_writer_data(writer);
    if (data != NULL) {
        box_buf_move(reply, data);
    }
    box_wire_writer_free(writer);
}

static bool dispatch(int32_t peer_pid, uint32_t code, const uint8_t *body, size_t size, int fd,
                     box_buf_t *reply) {
    (void)peer_pid;
    box_wire_reader_t reader;
    box_wire_reader_init(&reader, body, size);
    box_wire_writer_t writer;
    box_wire_writer_init(&writer);
    link_client_local_state_t *current = state();
    if (current == NULL) {
        box_wire_writer_free(&writer);
        return false;
    }

    switch (code) {
        case BOX_LINK_SOCK_ATTACH_REGION: {
            // 对端把自己的发送区交过来，我们只读映射它。
            adopt_region(current, fd);
            box_wire_write_i32(&writer, BOX_LINK_OK);
            reply_finish(&writer, reply);
            return true;
        }
        case BOX_LINK_SOCK_QUIT: {
            // 先写好回包再安排退出：schedule_quit 起独立线程延迟 SIGKILL，本函数立刻
            // 返回让读线程把回包写出去。
            box_wire_write_i32(&writer, BOX_LINK_OK);
            reply_finish(&writer, reply);
            schedule_quit();
            return true;
        }
        case BOX_LINK_SOCK_SET_HIDDEN_LIBRARIES: {
            box_name_list_t libraries = BOX_NAME_LIST_INIT;
            if (!box_wire_read_strings(&reader, &libraries, BOX_LINK_MAX_HIDDEN_LIBRARIES,
                                       BOX_LINK_MAX_LIBRARY_NAME)) {
                box_wire_write_i32(&writer, BOX_LINK_ERR_BAD_ARGUMENT);
                reply_finish(&writer, reply);
                box_name_list_release(&libraries);
                return true;
            }
            const size_t applied = box_link_set_hidden_libraries(&libraries);
            box_name_list_release(&libraries);
            atomic_store_explicit(&current->hidden_count, (int)applied, memory_order_release);
            box_wire_write_i32(&writer, BOX_LINK_OK);
            box_wire_write_i32(&writer, (int32_t)applied);
            reply_finish(&writer, reply);
            return true;
        }
        case BOX_LINK_SOCK_SET_LIBRARY_SETS: {
            box_config_library_sets_t sets;
            box_config_library_sets_init(&sets);
            if (!box_wire_read_library_sets(&reader, &sets)) {
                box_config_library_sets_free(&sets);
                box_wire_write_i32(&writer, BOX_LINK_ERR_BAD_ARGUMENT);
                reply_finish(&writer, reply);
                return true;
            }
            const size_t applied = box_link_set_library_sets(&sets);
            box_config_library_sets_free(&sets);
            atomic_store_explicit(&current->hidden_count, (int)applied, memory_order_release);
            box_wire_write_i32(&writer, BOX_LINK_OK);
            box_wire_write_i32(&writer, (int32_t)applied);
            reply_finish(&writer, reply);
            return true;
        }
        case BOX_LINK_SOCK_SET_CLIENT_CONFIG: {
            box_link_remote_config_t config;
            box_link_remote_config_init(&config);
            if (!box_wire_read_remote_config(&reader, &config)) {
                box_wire_write_i32(&writer, BOX_LINK_ERR_BAD_ARGUMENT);
                reply_finish(&writer, reply);
                return true;
            }
            apply_remote_config(&config);
            box_wire_write_i32(&writer, BOX_LINK_OK);
            reply_finish(&writer, reply);
            return true;
        }
        case BOX_LINK_SOCK_INVOKE: {
            int32_t function_id = 0;
            int32_t use_region = 0;
            if (!box_wire_read_i32(&reader, &function_id) ||
                !box_wire_read_i32(&reader, &use_region)) {
                box_wire_write_i32(&writer, BOX_LINK_ERR_BAD_ARGUMENT);
                box_wire_write_i32(&writer, 0);
                reply_finish(&writer, reply);
                return true;
            }
            box_buf_t payload = BOX_BUF_INIT;
            if (use_region != 0) {
                int32_t length = 0;
                if (!box_wire_read_i32(&reader, &length) || length < 0 ||
                    (size_t)length > BOX_LINK_MAX_PAYLOAD) {
                    box_wire_write_i32(&writer, BOX_LINK_ERR_BAD_ARGUMENT);
                    box_wire_write_i32(&writer, 0);
                    reply_finish(&writer, reply);
                    return true;
                }
                bool matched = false;
                pthread_mutex_lock(&current->region_mutex);
                matched = box_link_shm_read_record(current->inbox, &payload) &&
                          payload.size == (size_t)length;
                pthread_mutex_unlock(&current->region_mutex);
                if (!matched) {
                    box_buf_free(&payload);
                    box_wire_write_i32(&writer, BOX_LINK_ERR_REMOTE);
                    box_wire_write_i32(&writer, 0);
                    reply_finish(&writer, reply);
                    return true;
                }
            } else if (!box_wire_read_bytes(&reader, &payload, BOX_LINK_MAX_PAYLOAD)) {
                box_buf_free(&payload);
                box_wire_write_i32(&writer, BOX_LINK_ERR_BAD_ARGUMENT);
                box_wire_write_i32(&writer, 0);
                reply_finish(&writer, reply);
                return true;
            }

            box_buf_t result = BOX_BUF_INIT;
            if (!box_link_dispatch_handler(function_id, payload.data, payload.size, &result)) {
                box_buf_free(&payload);
                box_buf_free(&result);
                box_wire_write_i32(&writer, BOX_LINK_ERR_REMOTE);
                box_wire_write_i32(&writer, 0);
                reply_finish(&writer, reply);
                return true;
            }
            box_buf_free(&payload);

            // 回包同样优先走共享内存，超限就退回内联（内联上限即载荷上限）。
            bool reply_region = false;
            if (result.size > BOX_LINK_INLINE_LIMIT && current->outbox != NULL) {
                pthread_mutex_lock(&current->region_mutex);
                reply_region = box_link_shm_write_record(current->outbox, result.data,
                                                         result.size);
                pthread_mutex_unlock(&current->region_mutex);
            }
            if (reply_region) {
                box_wire_write_i32(&writer, BOX_LINK_OK);
                box_wire_write_i32(&writer, 1);
                box_wire_write_i32(&writer, (int32_t)result.size);
            } else if (result.size > BOX_LINK_MAX_PAYLOAD) {
                LOGW("link: handler %d produced %zu bytes (limit %zu); rejected", function_id,
                     result.size, (size_t)BOX_LINK_MAX_PAYLOAD);
                box_wire_write_i32(&writer, BOX_LINK_ERR_TOO_LARGE);
                box_wire_write_i32(&writer, 0);
            } else {
                box_wire_write_i32(&writer, BOX_LINK_OK);
                box_wire_write_i32(&writer, 0);
                box_wire_write_buf(&writer, &result);
            }
            box_buf_free(&result);
            reply_finish(&writer, reply);
            return true;
        }
        default:
            break;
    }
    box_wire_writer_free(&writer);
    return false;
}

// 环境变量里解析出 vpid。只有 BOX_VPID（或 VMCore.native_setVpid 提前写入的那个值）
// 算数；解析失败返回 BOX_PRELOAD_VPID_UNKNOWN。
static int32_t resolve_vpid(void) {
    const char *value = getenv(BOX_PRELOAD_VPID_ENV_NAME);
    if (value != NULL && value[0] != '\0') {
        char *end = NULL;
        const long parsed = strtol(value, &end, 10);
        if (end != value && parsed >= 0 && parsed <= 0x7FFFFFFF) {
            return (int32_t)parsed;
        }
    }
    // ART 进程在 VMCore.native_setVpid 之前还没有 vpid。
    return BOX_PRELOAD_VPID_UNKNOWN;
}

// 把身份/配置写进本进程状态，并确保发送区存在。两条入口（构造函数与
// VMCore.native_setVpid）共用。
//
// vpid 在这里有两种含义，由 is_child 区分：
//   * is_child == false：这是本进程自己的 vpid，parentVpid 记 -1（虚拟应用主进程）。
//   * is_child == true ：这是父进程的 vpid，本进程的 vpid 由 service 分配，要等注册
//     回包才知道。
static void prepare_state(int32_t vpid, bool is_child) {
    box_link_client_info_t seed;
    box_link_client_info_init(&seed);
    seed.pid = (int32_t)getpid();
    seed.vpid = vpid;
    seed.parent_vpid = is_child ? vpid : BOX_LINK_ROOT_PARENT_VPID;

    link_client_local_state_t *current = state();
    if (current == NULL) {
        return;
    }
    pthread_mutex_lock(&current->mutex);
    current->info = seed;
    // 数据面：先建好本进程的发送区。建不起来（低版本没有 memfd/ashmem）就退化成
    // 全内联，功能不受影响。
    if (current->outbox == NULL) {
        // C: 旧实现直接 new Region；C 里 create 失败返回 NULL，语义相同（保持 NULL
        //    就是退回全内联）。
        current->outbox = box_link_shm_create();
    }
    pthread_mutex_unlock(&current->mutex);
}

// 注册回包里解析出来的本进程 vpid；还没拿到就当 fallback 用。子孙进程的 vpid 由
// service 现分配，和 BOX_VPID 里那个（父进程的）不是一个值。
static int32_t own_vpid_or(int32_t fallback) {
    link_client_local_state_t *current = state();
    if (current == NULL) {
        return fallback;
    }
    pthread_mutex_lock(&current->mutex);
    const int32_t vpid = current->info.vpid >= 0 ? current->info.vpid : fallback;
    pthread_mutex_unlock(&current->mutex);
    return vpid;
}

void box_link_preload_init(void) {
    const int32_t vpid = resolve_vpid();

    // ART 进程（zygote fork）在 VMCore.native_setVpid 之前没有 vpid：这时只把模块列表
    // 跑起来（hide/io/syscall 先装 hook），link 的传输层等 set_vpid 再启动。
    if (vpid < 0) {
        prepare_state(BOX_PRELOAD_VPID_UNKNOWN, false /* is_child */);
        return;
    }

    // preload 构造函数能读到 BOX_VPID，说明本进程是被 exec 出来的子孙进程：那个值是
    // **父进程**的 vpid，我们自己还没有，由 service 分配。
    prepare_state(vpid, true /* is_child */);
    box_link_client_info_t seed;
    box_link_client_info_init(&seed);
    seed.pid = (int32_t)getpid();
    seed.vpid = vpid;
    seed.parent_vpid = vpid;
    if (!box_link_client_start(&seed, true /* report_as_child */, &dispatch, &on_registered)) {
        LOGW("link: unable to start the socket transport");
        return;
    }

    // 必须组件：拿到 clientconfig 之后才继续 preload（preload.c 里 link 排在最前，
    // 这里阻塞返回，hide/io/syscall 才会接着安装）。
    if (box_link_client_wait_for_first_config(k_bootstrap_wait_ms)) {
        // 自己的 vpid 可能不是 BOX_VPID 里那个（子孙进程由 service 现分配），所以落给
        // io 的一定是回包里解析出来的值。
        const int32_t own_vpid = own_vpid_or(vpid);
        box_io_set_vpid(own_vpid);
        LOGI("link: clientconfig received (vpid=%d, parent=%d); continuing preload", own_vpid,
             vpid);
    } else {
        // service 还没就绪 / 被拒绝。降级继续，别把进程永久卡在构造函数里；后台线程会
        // 继续重试，配置到了再补上。
        LOGW("link: clientconfig not received within %d ms (vpid=%d); continuing",
             k_bootstrap_wait_ms, vpid);
    }
}

bool box_link_set_vpid(int32_t vpid, bool wait_for_config) {
    if (vpid < 0) {
        return false;
    }
    // 先落 vpid：即使注册失败，exec 子进程时也能把正确的 BOX_VPID 传下去。
    box_io_set_vpid(vpid);
    // VMCore.native_setVpid 传进来的是**本进程自己**的 vpid（来自 ClientConfig），所以
    // 这里不是子进程上报路径。
    prepare_state(vpid, false /* is_child */);

    box_link_client_info_t seed;
    box_link_client_info_init(&seed);
    seed.pid = (int32_t)getpid();
    seed.vpid = vpid;
    seed.parent_vpid = BOX_LINK_ROOT_PARENT_VPID;
    if (!box_link_client_start(&seed, false /* report_as_child */, &dispatch, &on_registered)) {
        return false;
    }
    if (!wait_for_config) {
        return true;
    }
    const bool ready = box_link_client_wait_for_first_config(k_bootstrap_wait_ms);
    if (!ready) {
        LOGW("link: clientconfig not received within %d ms (vpid=%d)", k_bootstrap_wait_ms,
             vpid);
    }
    return ready;
}

bool box_link_client_invoke_service(int32_t function_id, const uint8_t *data, size_t size,
                                   box_buf_t *reply) {
    link_client_local_state_t *current = state();
    if (current == NULL) {
        return false;
    }
    if (!box_link_client_connected()) {
        return false;
    }
    return invoke_with_region(current, function_id, data, size, reply);
}
