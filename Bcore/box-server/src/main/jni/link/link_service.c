/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
 
// 服务进程（宿主 :black）侧的 link 注册表与下发实现（service 侧专属，只编进
// libbmlink.so；两端共用的协议/传输/数据面仍在 Bcore/box-native/src/main/jni/link/）。
//
// 设计要点：
//   * 注册表按 pid 索引。身份优先问 Java 侧装的 ClientResolver（内部走
//     BProcessManager.findProcessByPid），认不出再用客户端自报的身份，最后沿 ppid
//     链找已注册的虚拟进程祖先 —— 后者覆盖了 `ls` / `sh` / fork 出来的子进程。
//   * 每个客户端一份运行时配置：装了 ConfigResolver 就按身份现算（不同虚拟应用
//     的目录前缀不同），否则用 service_set_remote_config 的兜底值。
//   * 注册回包里直接带上当前生效的配置与框架名单（隐藏 / 自身 / shim / 自有目录），
//     省一次往返。**绝不能**在注册
//     的处理函数里再用同一连接发同步请求 —— 那个函数正跑在这条连接的读线程上，
//     回包永远没人读，必然等满超时。
//
// C: 旧实现是 namespace box 里的匿名 namespace + class LinkService 静态成员函数；
//    C 里全部改成文件级 static 函数与 box_link_service_* 公共函数。C++ 容器的替换：
//      std::vector<Client>            -> 可增长数组 + client_count/client_capacity
//      std::vector<int32_t>（pid 表） -> malloc 出来的 int32_t 数组
//      std::vector<uint8_t>           -> box_buf_t
//      Config::LibrarySets            -> box_config_library_sets_t
//      Link::ClientInfo/RemoteConfig  -> 同名 C 结构体 + *_init()
//      std::lock_guard                -> 成对的 pthread_mutex_lock/unlock（每个函数
//                                        只保留一个出口标签，见 C_STYLE.md 第 4 节）

#include "link_service.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <pthread.h>

#include "config/config.h"
#include "link/link.h"
#include "link_ancestry.h"
#include "log.h"

// 一个已注册的进程。数据面两个方向各一块共享内存：
//   inbox  —— 对端（客户端）的发送区，我们只读映射，用来取函数调用的载荷；
//   outbox —— 我们自己的发送区，把 fd 交给对端后由对端只读映射。
// 建不起来时（老设备没有 memfd/ashmem）两个都是 NULL，全部走内联。
typedef struct link_service_client {
    box_link_client_info_t info;
    box_link_remote_config_t config;
    box_link_shm_region_t *inbox;
    box_link_shm_region_t *outbox;
    // 是否已经把 outbox 的 fd 交给对端。只在首次发起大载荷调用时懒做。
    bool outbox_sent;
} link_service_client_t;

typedef struct link_service_state {
    pthread_mutex_t mutex;
    // 保护两块环形区的读写。数据面是「单生产者单消费者」设计的，但同一块
    // 发送区其实有两个写者 —— 我们这个进程的主动调用，以及我们处理对端
    // 请求时写回包 —— 所以必须串行化。
    //
    // 加锁顺序固定为 mutex → region_mutex（绝不反过来），因此不会死锁；
    // 也绝不在持有 region_mutex 时发 socket 请求。
    pthread_mutex_t region_mutex;
    link_service_client_t *clients;
    size_t client_count;
    size_t client_capacity;
    // 框架自有 native 制品的整份名单（隐藏 / 自身 / shim / 自有目录 / 探针）。
    // 注册回包与运行期下发都用它；各桶的 has_* 标志表示「这一桶是否已下发」。
    box_config_library_sets_t library_sets;
    box_link_remote_config_t fallback_config;
    bool has_fallback_config;
    box_link_service_client_resolver_t client_resolver;
    box_link_service_config_resolver_t config_resolver;
    box_link_service_vpid_resolver_t vpid_resolver;
    box_link_service_child_resolver_t child_resolver;
    box_link_service_client_gone_t client_gone;
} link_service_state_t;

// C: 旧实现是函数内 static State*（heap-new 且永不析构）：本库在宿主进程里只活一份，
//    进程退出由内核回收。C 里改成文件作用域静态对象 + pthread_once 一次性初始化 ——
//    同样没有析构器（clients 数组与四份名单故意不释放），语义一致。
static link_service_state_t g_state;
static pthread_once_t g_state_once = PTHREAD_ONCE_INIT;

static void link_service_state_init(void) {
    pthread_mutex_init(&g_state.mutex, NULL);
    pthread_mutex_init(&g_state.region_mutex, NULL);
    g_state.clients = NULL;
    g_state.client_count = 0;
    g_state.client_capacity = 0;
    box_config_library_sets_init(&g_state.library_sets);
    box_link_remote_config_init(&g_state.fallback_config);
    g_state.has_fallback_config = false;
    g_state.client_resolver = NULL;
    g_state.config_resolver = NULL;
    g_state.vpid_resolver = NULL;
    g_state.child_resolver = NULL;
    g_state.client_gone = NULL;
}

static link_service_state_t *state(void) {
    pthread_once(&g_state_once, &link_service_state_init);
    return &g_state;
}

// ------------------------------------------------------------------
// 小工具（C: 替掉 C++ 容器的隐式拷贝/赋值）
// ------------------------------------------------------------------

// C: 旧的 `dst = src`（std::vector 赋值 = 整份替换）在 C 里要写成 clear + copy ——
//    box_name_list_copy 是追加语义，不清空就会把旧条目留在前面。
static void name_list_assign(box_name_list_t *dst, const box_name_list_t *src) {
    if (dst == NULL || src == NULL) {
        return;
    }
    box_name_list_clear(dst);
    (void) box_name_list_copy(dst, src);
}

// C: 等价于旧的 `dst = src`（Config::LibrarySets 的默认拷贝赋值：四个标志 + 四份表）。
static void library_sets_assign(box_config_library_sets_t *dst,
                                const box_config_library_sets_t *src) {
    if (dst == NULL || src == NULL) {
        return;
    }
    dst->has_hidden = src->has_hidden;
    dst->has_self = src->has_self;
    dst->has_shim = src->has_shim;
    dst->has_directories = src->has_directories;
    name_list_assign(&dst->hidden, &src->hidden);
    name_list_assign(&dst->self, &src->self);
    name_list_assign(&dst->shim, &src->shim);
    name_list_assign(&dst->directories, &src->directories);
}

// C: 旧的 `*out = *in`（结构体整体赋值）。C 里 C 结构体直接赋值即可，但 info/config
//    都是「内嵌定长字符数组」的 POD，memcpy 语义完全一致；这里显式写出来免得读代码
//    的人以为漏掉了 name 列表之类的间接成员。
static void client_copy(box_link_client_info_t *dst, const box_link_client_info_t *src) {
    *dst = *src;
}

static void remote_config_copy(box_link_remote_config_t *dst,
                               const box_link_remote_config_t *src) {
    *dst = *src;
}

// C: 旧的 `*reply = std::move(writer.data())`。writer 的 buffer 被搬走（原对象归零），
//    随后 writer_free 就是 no-op —— 与旧的 move 语义一致。
static void reply_take_writer(box_buf_t *reply, box_wire_writer_t *writer) {
    if (reply == NULL || writer == NULL) {
        return;
    }
    box_buf_move(reply, box_wire_writer_data(writer));
    box_wire_writer_free(writer);
}

// C: 旧实现里「只回一个 i32 状态码」的四行重复出现多次（构造 Writer → i32 →
//    *reply = move(writer.data())），这里抽成一个函数，行为逐个对应。
static void reply_with_code(box_buf_t *reply, int32_t code) {
    box_wire_writer_t writer;
    box_wire_writer_init(&writer);
    box_wire_write_i32(&writer, code);
    reply_take_writer(reply, &writer);
}

// C: 旧实现里 handle_invoke 的两处「i32 状态码 + i32 0」回包。
static void reply_with_code_and_zero(box_buf_t *reply, int32_t code) {
    box_wire_writer_t writer;
    box_wire_writer_init(&writer);
    box_wire_write_i32(&writer, code);
    box_wire_write_i32(&writer, 0);
    reply_take_writer(reply, &writer);
}

// 锁内查找（调用方保证持有 mutex）。找不到返回 NULL。
static link_service_client_t *find_client_locked(link_service_state_t *s, int32_t pid) {
    for (size_t i = 0; i < s->client_count; ++i) {
        if (s->clients[i].info.pid == pid) {
            return &s->clients[i];
        }
    }
    return NULL;
}

// 锁内追加（调用方保证持有 mutex，且已检查注册表上限）。
static bool clients_push_locked(link_service_state_t *s, const link_service_client_t *client) {
    if (s->client_count == s->client_capacity) {
        const size_t next = s->client_capacity == 0 ? 8 : s->client_capacity * 2;
        link_service_client_t *slots =
                (link_service_client_t *) realloc(s->clients, next * sizeof(*slots));
        if (slots == NULL) {
            LOGW("link: out of memory growing the registry");
            return false;
        }
        s->clients = slots;
        s->client_capacity = next;
    }
    s->clients[s->client_count] = *client;
    ++s->client_count;
    return true;
}

// vpid → 完整身份 + 运行期配置。成功时 info/config 都填好（pid/uid 仍由调用方
// 以内核 SO_PEERCRED 为准覆盖）。解析器必须在锁外调用：它会回调 Java
// （BProcessManager），持锁调用必然自锁。
static bool resolve_client_by_vpid(int32_t vpid, box_link_client_info_t *info,
                                   box_link_remote_config_t *config) {
    if (vpid < 0 || info == NULL || config == NULL) {
        return false;
    }

    box_link_service_vpid_resolver_t resolver = NULL;
    {
        link_service_state_t *s = state();
        pthread_mutex_lock(&s->mutex);
        resolver = s->vpid_resolver;
        pthread_mutex_unlock(&s->mutex);
    }
    if (resolver == NULL) {
        return false;
    }

    box_link_client_info_t resolved;
    box_link_client_info_init(&resolved);
    box_link_remote_config_t computed;
    box_link_remote_config_init(&computed);
    if (!resolver(vpid, &resolved, &computed)) {
        return false;
    }
    resolved.vpid = vpid;
    client_copy(info, &resolved);
    remote_config_copy(config, &computed);
    return true;
}

// 扫描已注册表里第一条匹配的 pid（仅用于按 pid 回退时判断重复注册）。
static bool is_registered_pid(int32_t pid, void *context) {
    (void) context;
    link_service_state_t *s = state();
    pthread_mutex_lock(&s->mutex);
    const bool found = find_client_locked(s, pid) != NULL;
    pthread_mutex_unlock(&s->mutex);
    return found;
}

// 把 incoming 里带 has_* 标志的桶覆盖到 target 上（其余桶保留）。
// 语义与客户端侧的 config::publish 一致：没有标志 = 不动，有标志 = 整份替换。
static void merge_library_sets(box_config_library_sets_t *target,
                               const box_config_library_sets_t *incoming) {
    if (target == NULL || incoming == NULL) {
        return;
    }
    if (incoming->has_hidden) {
        target->has_hidden = true;
        name_list_assign(&target->hidden, &incoming->hidden);
    }
    if (incoming->has_self) {
        target->has_self = true;
        name_list_assign(&target->self, &incoming->self);
    }
    if (incoming->has_shim) {
        target->has_shim = true;
        name_list_assign(&target->shim, &incoming->shim);
    }
    if (incoming->has_directories) {
        target->has_directories = true;
        name_list_assign(&target->directories, &incoming->directories);
    }
}

// 给一个身份算运行时配置：优先解析器，其次兜底值。
// C: 旧实现返回 RemoteConfig（值返回）；C 里改成写进 out，调用方负责初始化。
static void config_for(box_link_remote_config_t *out, const box_link_client_info_t *info) {
    if (out == NULL || info == NULL) {
        return;
    }
    link_service_state_t *s = state();
    box_link_service_config_resolver_t resolver = NULL;
    box_link_remote_config_t fallback;
    box_link_remote_config_init(&fallback);
    bool has_fallback = false;
    {
        pthread_mutex_lock(&s->mutex);
        resolver = s->config_resolver;
        remote_config_copy(&fallback, &s->fallback_config);
        has_fallback = s->has_fallback_config;
        pthread_mutex_unlock(&s->mutex);
    }
    if (resolver != NULL) {
        box_link_remote_config_t computed;
        box_link_remote_config_init(&computed);
        if (resolver(info, &computed)) {
            remote_config_copy(out, &computed);
            return;
        }
    }
    if (has_fallback) {
        remote_config_copy(out, &fallback);
        return;
    }
    box_link_remote_config_init(out);
}

// pid → 身份。返回 false 表示这个 pid 不属于任何虚拟应用。
static bool resolve_client(int32_t pid, const box_link_client_info_t *reported,
                           box_link_client_info_t *out) {
    if (out == NULL) {
        return false;
    }
    box_link_client_info_t info;
    box_link_client_info_init(&info);
    info.pid = pid;

    box_link_service_client_resolver_t resolver = NULL;
    {
        link_service_state_t *s = state();
        pthread_mutex_lock(&s->mutex);
        resolver = s->client_resolver;
        pthread_mutex_unlock(&s->mutex);
    }
    if (resolver != NULL) {
        box_link_client_info_t from_resolver;
        box_link_client_info_init(&from_resolver);
        if (resolver(pid, &from_resolver)) {
            // pid 以内核给的为准，其余字段用解析器的（它可能比 pid 更早
            // 记录下这个进程的身份）。
            from_resolver.pid = pid;
            client_copy(out, &from_resolver);
            return true;
        }
    }

    // 客户端自报：ART 进程在 Java 起来之后知道自己是谁（ClientConfig），
    // 由它自己上报比沿父链猜更准。pid 仍然以内核为准。
    if (reported != NULL && reported->process_name[0] != '\0') {
        box_link_client_info_t from_client = *reported;
        from_client.pid = pid;
        client_copy(out, &from_client);
        return true;
    }

    // 最后一条路：沿 ppid 链找已经注册过的虚拟进程祖先。exec 出来的
    // `ls` / `sh` 与 fork 出来的子进程都在这里归属。
    int32_t ancestor = -1;
    if (box_link_ancestry_find_ancestor(pid, &is_registered_pid, NULL, &ancestor)) {
        link_service_state_t *s = state();
        pthread_mutex_lock(&s->mutex);
        link_service_client_t *client = find_client_locked(s, ancestor);
        if (client != NULL) {
            box_link_client_info_t inherited = client->info;
            // pid 与进程名必须换成自己的：它不是为了继承身份，而是为了
            // 继承"属于哪个虚拟应用"。祖先的 vpid 就是这个进程的 parentVpid。
            inherited.pid = pid;
            inherited.parent_vpid = client->info.vpid;
            inherited.vpid = BOX_LINK_ROOT_PARENT_VPID;
            inherited.process_name[0] = '\0';
            client_copy(out, &inherited);
            pthread_mutex_unlock(&s->mutex);
            return true;
        }
        pthread_mutex_unlock(&s->mutex);
    }
    return false;
}

static void release_regions(link_service_client_t *client) {
    if (client == NULL) {
        return;
    }
    box_link_shm_destroy(client->inbox);
    box_link_shm_destroy(client->outbox);
    client->inbox = NULL;
    client->outbox = NULL;
    client->outbox_sent = false;
}

// ------------------------------------------------------------------
// 下发（都在非读线程上调用：server_request 是同步的）
// ------------------------------------------------------------------

// C: 旧实现的三个 push_* 都是「Writer 编码 → server_request → Reader 解 i32 结果」。
//    回包缓冲改成 box_buf_t，用完必须 free（C++ 的 vector 是自动释放的）。
static bool push_library_sets_to(int32_t pid, const box_config_library_sets_t *sets) {
    box_wire_writer_t writer;
    box_wire_writer_init(&writer);
    box_wire_write_library_sets(&writer, sets);
    box_buf_t *body = box_wire_writer_data(&writer);
    box_buf_t reply = BOX_BUF_INIT;
    const bool sent = box_link_server_request(pid, BOX_LINK_SOCK_SET_LIBRARY_SETS, body->data,
                                              body->size, &reply, 800);
    box_wire_writer_free(&writer);
    if (!sent) {
        box_buf_free(&reply);
        return false;
    }
    box_wire_reader_t reader;
    box_wire_reader_init(&reader, reply.data, reply.size);
    int32_t result = BOX_LINK_ERR_REMOTE;
    const bool ok = box_wire_read_i32(&reader, &result);
    box_buf_free(&reply);
    return ok && result == BOX_LINK_OK;
}

static bool push_hidden_to(int32_t pid, const box_name_list_t *libraries) {
    box_wire_writer_t writer;
    box_wire_writer_init(&writer);
    box_wire_write_strings(&writer, libraries);
    box_buf_t *body = box_wire_writer_data(&writer);
    box_buf_t reply = BOX_BUF_INIT;
    const bool sent = box_link_server_request(pid, BOX_LINK_SOCK_SET_HIDDEN_LIBRARIES, body->data,
                                              body->size, &reply, 800);
    box_wire_writer_free(&writer);
    if (!sent) {
        box_buf_free(&reply);
        return false;
    }
    box_wire_reader_t reader;
    box_wire_reader_init(&reader, reply.data, reply.size);
    int32_t result = BOX_LINK_ERR_REMOTE;
    const bool ok = box_wire_read_i32(&reader, &result);
    box_buf_free(&reply);
    return ok && result == BOX_LINK_OK;
}

static bool push_config_to(int32_t pid, const box_link_remote_config_t *config) {
    box_wire_writer_t writer;
    box_wire_writer_init(&writer);
    box_wire_write_remote_config(&writer, config);
    box_buf_t *body = box_wire_writer_data(&writer);
    box_buf_t reply = BOX_BUF_INIT;
    const bool sent = box_link_server_request(pid, BOX_LINK_SOCK_SET_CLIENT_CONFIG, body->data,
                                              body->size, &reply, 800);
    box_wire_writer_free(&writer);
    if (!sent) {
        box_buf_free(&reply);
        return false;
    }
    box_wire_reader_t reader;
    box_wire_reader_init(&reader, reply.data, reply.size);
    int32_t result = BOX_LINK_ERR_REMOTE;
    const bool ok = box_wire_read_i32(&reader, &result);
    box_buf_free(&reply);
    return ok && result == BOX_LINK_OK;
}

static bool push_quit_to(const link_service_client_t *client) {
    // 单播，且不等回包：对端收到后立刻安排 SIGKILL，回包可能是最后一条
    // 能被写出的消息 —— 用长超时等它没有意义。
    //
    // C: 旧实现即使空 body 也会构造一个 Writer 再取 data()；空 writer 的 buffer 是
    //    (NULL, 0)，这里直接传 NULL/0，线格式完全一致（build_message 只按 size 拷贝）。
    box_buf_t reply = BOX_BUF_INIT;
    const bool ok = box_link_server_request(client->info.pid, BOX_LINK_SOCK_QUIT, NULL, 0, &reply,
                                            200);
    box_buf_free(&reply);
    return ok;
}

// 把我们的发送区 fd 交给对端（懒做）。**必须在注册表锁外调用**：这是一次
// 同步请求，对端要 mmap 完才回包，持锁跑它会把整张注册表堵住。
static bool hand_outbox_to(int32_t pid, box_link_shm_region_t *region) {
    box_buf_t reply = BOX_BUF_INIT;
    const bool sent = box_link_server_send_fd(pid, BOX_LINK_SOCK_ATTACH_REGION, NULL, 0,
                                              box_link_shm_fd_of(region), &reply, 300);
    if (!sent) {
        box_buf_free(&reply);
        return false;
    }
    box_wire_reader_t reader;
    box_wire_reader_init(&reader, reply.data, reply.size);
    int32_t result = BOX_LINK_ERR_REMOTE;
    const bool ok = box_wire_read_i32(&reader, &result);
    box_buf_free(&reply);
    return ok && result == BOX_LINK_OK;
}

// 取（必要时创建）某个进程的服务端发送区。只在锁内调用，不做 IO。
static box_link_shm_region_t *outbox_for_locked(link_service_client_t *client) {
    if (client->outbox == NULL) {
        client->outbox = box_link_shm_create();
    }
    return client->outbox;
}

// 反向调用客户端的一个函数。大载荷走共享内存。
//
// 锁只能一段一段拿：注册表的锁在「发同步请求」期间绝不能持有（对端回包要
// 先由另一条线程处理，而那条线程可能要拿同一把锁）。
static bool invoke_client(int32_t pid, int32_t function_id, const uint8_t *data, size_t size,
                          box_buf_t *reply) {
    link_service_state_t *s = state();
    bool result = false;
    box_buf_t payload = BOX_BUF_INIT;
    box_buf_t reply_body = BOX_BUF_INIT;

    // 1. 找到目标并准备发送区（纯本地，锁内）。
    box_link_shm_region_t *outbox = NULL;
    bool need_hand = false;
    bool can_use_region = false;
    {
        pthread_mutex_lock(&s->mutex);
        link_service_client_t *client = find_client_locked(s, pid);
        if (client != NULL && size > BOX_LINK_INLINE_LIMIT) {
            outbox = outbox_for_locked(client);
            need_hand = outbox != NULL && !client->outbox_sent;
            can_use_region = outbox != NULL;
        }
        pthread_mutex_unlock(&s->mutex);
    }
    if (size > BOX_LINK_INLINE_LIMIT && !can_use_region) {
        if (size > BOX_LINK_MAX_PAYLOAD) {
            LOGW("link: payload of %zu bytes exceeds the limit (%zu)", size,
                 (size_t) BOX_LINK_MAX_PAYLOAD);
            return false;
        }
        // 建不起共享内存：退回全内联，功能不受影响。
    }

    // 2. 首次需要时把发送区交给对端（锁外，同步请求）。
    bool used_region = false;
    if (need_hand) {
        if (hand_outbox_to(pid, outbox)) {
            pthread_mutex_lock(&s->mutex);
            link_service_client_t *client = find_client_locked(s, pid);
            if (client != NULL) {
                client->outbox_sent = true;
            }
            pthread_mutex_unlock(&s->mutex);
        } else {
            LOGW("link: unable to hand the shared region to pid=%d; "
                 "sending the payload inline",
                 pid);
        }
    }
    if (can_use_region) {
        pthread_mutex_lock(&s->region_mutex);
        used_region = box_link_shm_write_record(outbox, data, size);
        pthread_mutex_unlock(&s->region_mutex);
    }

    box_wire_writer_t writer;
    box_wire_writer_init(&writer);
    box_wire_write_i32(&writer, function_id);
    box_wire_write_i32(&writer, used_region ? 1 : 0);
    if (used_region) {
        box_wire_write_i32(&writer, (int32_t) size);
    } else {
        box_wire_write_bytes(&writer, data, size);
    }

    box_buf_t *body = box_wire_writer_data(&writer);
    const bool sent = box_link_server_request(pid, BOX_LINK_SOCK_INVOKE, body->data, body->size,
                                              &reply_body, 800);
    box_wire_writer_free(&writer);
    if (!sent) {
        goto done;
    }

    {
        box_wire_reader_t reader;
        box_wire_reader_init(&reader, reply_body.data, reply_body.size);
        int32_t status = BOX_LINK_ERR_REMOTE;
        if (!box_wire_read_i32(&reader, &status) || status != BOX_LINK_OK) {
            goto done;
        }
        int32_t reply_region = 0;
        if (!box_wire_read_i32(&reader, &reply_region)) {
            goto done;
        }
        if (reply_region != 0) {
            int32_t length = 0;
            if (!box_wire_read_i32(&reader, &length) || length < 0 ||
                (size_t) length > BOX_LINK_MAX_PAYLOAD) {
                goto done;
            }
            bool matched = false;
            pthread_mutex_lock(&s->mutex);
            pthread_mutex_lock(&s->region_mutex);
            link_service_client_t *client = find_client_locked(s, pid);
            if (client != NULL) {
                matched = box_link_shm_read_record(client->inbox, &payload) &&
                          payload.size == (size_t) length;
            }
            pthread_mutex_unlock(&s->region_mutex);
            pthread_mutex_unlock(&s->mutex);
            if (!matched) {
                LOGW("link: the shared region record of pid=%d does not match the "
                     "declared length",
                     pid);
                goto done;
            }
        } else if (!box_wire_read_bytes(&reader, &payload, BOX_LINK_MAX_PAYLOAD)) {
            goto done;
        }
    }

    if (reply != NULL) {
        box_buf_move(reply, &payload);
    }
    result = true;

    done:
    box_buf_free(&payload);
    box_buf_free(&reply_body);
    return result;
}

// ------------------------------------------------------------------
// 注册
// ------------------------------------------------------------------

// 装进注册表（按 pid 覆盖旧记录）。返回 false 表示注册表已满。
// C: 旧实现按值收 info/config（vector 里存副本）；C 里收 const 指针并整体复制。
static bool attach_locked(link_service_state_t *s, const box_link_client_info_t *info,
                          const box_link_remote_config_t *config) {
    link_service_client_t *existing = find_client_locked(s, info->pid);
    if (existing != NULL) {
        // 重连：保留数据面（inbox/outbox 仍然有效），只更新身份与配置。
        client_copy(&existing->info, info);
        remote_config_copy(&existing->config, config);
        return true;
    }
    if (s->client_count >= (size_t) BOX_LINK_MAX_REGISTERED_CLIENTS) {
        return false;
    }
    link_service_client_t client;
    box_link_client_info_init(&client.info);
    box_link_remote_config_init(&client.config);
    client.inbox = NULL;
    client.outbox = NULL;
    client.outbox_sent = false;
    client_copy(&client.info, info);
    remote_config_copy(&client.config, config);
    return clients_push_locked(s, &client);
}

// 注册请求的处理。**运行在对方连接的读线程上**，因此这里只能发回包，
// 不能再用这条连接发任何同步请求。
static bool handle_register(int32_t peer_pid, const uint8_t *body, size_t size,
                            box_buf_t *reply) {
    box_wire_reader_t reader;
    box_wire_reader_init(&reader, body, size);
    int32_t version = 0;
    int32_t vpid = -1;
    int32_t is_child = 0;
    if (!box_wire_read_i32(&reader, &version) || !box_wire_read_i32(&reader, &vpid) ||
        !box_wire_read_i32(&reader, &is_child)) {
        return false;
    }
    if (version != BOX_LINK_PROTOCOL_VERSION) {
        LOGW("link: pid=%d speaks protocol %d, expected %d", peer_pid, version,
             BOX_LINK_PROTOCOL_VERSION);
        reply_with_code(reply, BOX_LINK_ERR_VERSION);
        return true;
    }

    box_link_client_info_t info;
    box_link_client_info_init(&info);
    box_link_remote_config_t config;
    box_link_remote_config_init(&config);
    if (is_child != 0) {
        // 客户端报的是**父进程**的 vpid：它自己还没有 vpid。由 Java 侧从子
        // 进程池里分配一个、登记一条子孙记录，并把生成的 clientconfig 回给
        // 它 —— 这就是「自 vmpreload 来的进程提供父 vpid」那一侧的落点。
        box_link_service_child_resolver_t resolver = NULL;
        {
            link_service_state_t *s = state();
            pthread_mutex_lock(&s->mutex);
            resolver = s->child_resolver;
            pthread_mutex_unlock(&s->mutex);
        }
        if (resolver == NULL || vpid < 0) {
            reply_with_code(reply, BOX_LINK_ERR_PERMISSION);
            return true;
        }
        // 解析器必须锁外调用：它会回调 Java（BProcessManager.createChildProcess）。
        if (!resolver(vpid, peer_pid, &info, &config)) {
            reply_with_code(reply, BOX_LINK_ERR_PERMISSION);
            return true;
        }
    } else {
        // 首选按 vpid 一次性拿全（Java 解析器里查 BProcessManager）。解析器
        // 必须锁外调用 —— 它会回调 Java，持锁必然自锁。
        const bool resolved = resolve_client_by_vpid(vpid, &info, &config);
        if (!resolved) {
            // 回退：按 pid 的三级解析 + 兜底配置（兼容 vpid 未知 / 解析器未装）。
            if (!resolve_client(peer_pid, NULL, &info)) {
                // 认不出：可能是宿主自己的辅助进程，也可能是 vpid 还没被告诉的
                // 访客进程。客户端会放慢重试。
                reply_with_code(reply, BOX_LINK_ERR_PERMISSION);
                return true;
            }
            config_for(&config, &info);
        }
        if (info.vpid < 0 && info.parent_vpid >= 0) {
            // 三级解析的最后一级（沿 ppid 链找到已注册的祖先）只能给出「属于
            // 哪个虚拟应用」，给不出本进程自己的 vpid。这种情况同样要走子
            // 进程分配：报的是祖先的 vpid，拿回来的是自己的。
            box_link_service_child_resolver_t resolver = NULL;
            {
                link_service_state_t *s = state();
                pthread_mutex_lock(&s->mutex);
                resolver = s->child_resolver;
                pthread_mutex_unlock(&s->mutex);
            }
            if (resolver != NULL) {
                box_link_client_info_t child;
                box_link_client_info_init(&child);
                box_link_remote_config_t child_config;
                box_link_remote_config_init(&child_config);
                if (resolver(info.parent_vpid, peer_pid, &child, &child_config)) {
                    client_copy(&info, &child);
                    remote_config_copy(&config, &child_config);
                }
            }
        } else if (vpid >= 0) {
            // 客户报的就是自己的 vpid。parentVpid 交给解析器定：虚拟应用主进程
            // 是 -1（Link::ClientInfo 的默认值），子孙进程重新注册时则由 Java 侧那条
            // 记录给出真实父 vpid —— 这里不能一律写 -1，否则会把它抹掉。
            info.vpid = vpid;
            config.vpid = vpid;
        }
    }

    // pid 始终以内核 SO_PEERCRED 为准（子孙进程那条路上 info.vpid/parentVpid
    // 都是 Java 侧刚分配的结果，绝不能覆盖）。
    info.pid = peer_pid;

    // C: 旧的 Local `Config::LibrarySets sets;` 是空（四标志全 false、四表为空）；
    //    C 里必须 init 才有可用的表存储，所以提前分配、在函数出口 free。
    box_config_library_sets_t sets;
    box_config_library_sets_init(&sets);
    bool reject_full = false;
    {
        link_service_state_t *s = state();
        pthread_mutex_lock(&s->mutex);
        if (!attach_locked(s, &info, &config)) {
            reject_full = true;
        }
        if (!reject_full) {
            library_sets_assign(&sets, &s->library_sets);
        }
        pthread_mutex_unlock(&s->mutex);
    }

    if (reject_full) {
        LOGW("link: the registry is full (%zu clients); rejecting pid=%d",
             (size_t) BOX_LINK_MAX_REGISTERED_CLIENTS, peer_pid);
        reply_with_code(reply, BOX_LINK_ERR_TOO_LARGE);
        box_config_library_sets_free(&sets);
        return true;
    }

    box_wire_writer_t writer;
    box_wire_writer_init(&writer);
    box_wire_write_i32(&writer, BOX_LINK_OK);
    box_wire_write_client_info(&writer, &info);
    box_wire_write_i32(&writer, box_config_library_sets_is_empty(&sets) ? 0 : 1);
    box_wire_write_remote_config(&writer, &config);
    if (!box_config_library_sets_is_empty(&sets)) {
        box_wire_write_library_sets(&writer, &sets);
    }
    reply_take_writer(reply, &writer);
    box_config_library_sets_free(&sets);
    LOGI("link: pid=%d registered (%s, vpid=%d, parent=%d)", peer_pid,
         info.process_name[0] != '\0' ? info.process_name : "inherited", info.vpid,
         info.parent_vpid);
    return true;
}

// 把对端交过来的发送区映射成该客户端的 inbox。
static bool handle_attach_region(int32_t peer_pid, int fd, box_buf_t *reply) {
    if (fd < 0) {
        return false;
    }
    box_link_shm_region_t *region = box_link_shm_attach(fd);  // 成功时内部已 close(fd)
    if (region == NULL) {
        close(fd);
        return false;
    }
    box_link_shm_region_t *previous = NULL;
    {
        link_service_state_t *s = state();
        pthread_mutex_lock(&s->mutex);
        link_service_client_t *client = find_client_locked(s, peer_pid);
        if (client != NULL) {
            previous = client->inbox;
            client->inbox = region;
            region = NULL;
        }
        pthread_mutex_unlock(&s->mutex);
    }
    if (region != NULL) {
        // 这个 pid 还没注册（或者已经注销）：丢弃映射。
        box_link_shm_destroy(region);
    }
    box_link_shm_destroy(previous);

    reply_with_code(reply, BOX_LINK_OK);
    return true;
}

// 反向调用：对端调用本进程注册的函数。
static bool handle_invoke(int32_t peer_pid, const uint8_t *body, size_t size,
                          box_buf_t *reply) {
    box_wire_reader_t reader;
    box_wire_reader_init(&reader, body, size);
    int32_t function_id = 0;
    int32_t use_region = 0;
    if (!box_wire_read_i32(&reader, &function_id) || !box_wire_read_i32(&reader, &use_region)) {
        return false;
    }
    link_service_state_t *s = state();
    bool handled = false;
    box_buf_t payload = BOX_BUF_INIT;
    box_buf_t result = BOX_BUF_INIT;
    box_wire_writer_t writer;
    box_wire_writer_init(&writer);

    if (use_region != 0) {
        int32_t length = 0;
        if (!box_wire_read_i32(&reader, &length) || length < 0 ||
            (size_t) length > BOX_LINK_MAX_PAYLOAD) {
            goto done_unhandled;
        }
        bool found = false;
        pthread_mutex_lock(&s->mutex);
        pthread_mutex_lock(&s->region_mutex);
        link_service_client_t *client = find_client_locked(s, peer_pid);
        if (client != NULL) {
            found = box_link_shm_read_record(client->inbox, &payload) &&
                    payload.size == (size_t) length;
        }
        pthread_mutex_unlock(&s->region_mutex);
        pthread_mutex_unlock(&s->mutex);
        if (!found) {
            reply_with_code_and_zero(reply, BOX_LINK_ERR_REMOTE);
            handled = true;
            goto done_unhandled;
        }
    } else if (!box_wire_read_bytes(&reader, &payload, BOX_LINK_MAX_PAYLOAD)) {
        goto done_unhandled;
    }

    if (!box_link_dispatch_handler(function_id, payload.data, payload.size, &result)) {
        reply_with_code_and_zero(reply, BOX_LINK_ERR_REMOTE);
        handled = true;
        goto done_unhandled;
    }

    // 回包优先走共享内存（对端已经把自己的发送区交过来了，我们写进去让
    // 它读）；超限退回内联。
    bool reply_region = false;
    if (result.size > BOX_LINK_INLINE_LIMIT) {
        pthread_mutex_lock(&s->mutex);
        pthread_mutex_lock(&s->region_mutex);
        link_service_client_t *client = find_client_locked(s, peer_pid);
        if (client != NULL && client->outbox != NULL) {
            reply_region = box_link_shm_write_record(client->outbox, result.data, result.size);
        }
        pthread_mutex_unlock(&s->region_mutex);
        pthread_mutex_unlock(&s->mutex);
    }
    box_wire_write_i32(&writer, BOX_LINK_OK);
    if (reply_region) {
        box_wire_write_i32(&writer, 1);
        box_wire_write_i32(&writer, (int32_t) result.size);
    } else if (result.size > BOX_LINK_MAX_PAYLOAD) {
        LOGW("link: handler %d produced %zu bytes (limit %zu); rejected", function_id,
             result.size, (size_t) BOX_LINK_MAX_PAYLOAD);
        goto done_unhandled;
    } else {
        box_wire_write_i32(&writer, 0);
        box_wire_write_buf(&writer, &result);
    }
    reply_take_writer(reply, &writer);
    handled = true;

    done_unhandled:
    box_buf_free(&result);
    box_buf_free(&payload);
    box_wire_writer_free(&writer);
    return handled;
}

static bool link_service_dispatch(int32_t peer_pid, uint32_t code, const uint8_t *body,
                                  size_t size, int fd, box_buf_t *reply) {
    switch (code) {
        case BOX_LINK_SOCK_REGISTER:
            // 身份里的 uid 不再参与协议：虚拟进程真身一律以宿主 uid 运行，
            // socket 层 accept 时已用 SO_PEERCRED 校验过同 uid。
            return handle_register(peer_pid, body, size, reply);
        case BOX_LINK_SOCK_ATTACH_REGION:
            return handle_attach_region(peer_pid, fd, reply);
        case BOX_LINK_SOCK_INVOKE:
            return handle_invoke(peer_pid, body, size, reply);
        case BOX_LINK_SOCK_SET_HIDDEN_LIBRARIES:
        case BOX_LINK_SOCK_SET_LIBRARY_SETS:
            // 只接受服务端下发的方向；客户端不该发这两个。
            return false;
        default:
            break;
    }
    return false;
}

// C: 旧的 on_peer_gone 先用一个局部 vector 把要删的 Client 搬出来，锁外再销毁区域。
//    C 里用一个可增长数组做同样的事；realloc 失败时退化成「就地销毁」（那只在内存
//    极度紧张时发生，box_link_shm_destroy 只做 munmap/close，不碰 region_mutex，
//    因此不破坏 mutex → region_mutex 的加锁顺序）。
static void link_service_peer_gone(int32_t pid) {
    link_service_state_t *s = state();
    link_service_client_t *removed = NULL;
    size_t removed_count = 0;
    size_t removed_capacity = 0;
    size_t write = 0;
    bool out_of_memory = false;

    pthread_mutex_lock(&s->mutex);
    for (size_t read = 0; read < s->client_count; ++read) {
        link_service_client_t *client = &s->clients[read];
        if (client->info.pid == pid) {
            if (removed_count == removed_capacity) {
                const size_t next = removed_capacity == 0 ? 4 : removed_capacity * 2;
                link_service_client_t *slots =
                        (link_service_client_t *) realloc(removed, next * sizeof(*slots));
                if (slots == NULL) {
                    out_of_memory = true;
                    release_regions(client);
                    continue;
                }
                removed = slots;
                removed_capacity = next;
            }
            removed[removed_count] = *client;
            ++removed_count;
            continue;
        }
        if (write != read) {
            s->clients[write] = *client;
        }
        ++write;
    }
    s->client_count = write;
    pthread_mutex_unlock(&s->mutex);

    for (size_t i = 0; i < removed_count; ++i) {
        release_regions(&removed[i]);
    }
    free(removed);
    if (out_of_memory) {
        LOGW("link: unable to defer the shared region cleanup of pid=%d", pid);
    }
    if (removed_count == 0 && !out_of_memory) {
        return;
    }

    box_link_service_client_gone_t gone = NULL;
    pthread_mutex_lock(&s->mutex);
    gone = s->client_gone;
    pthread_mutex_unlock(&s->mutex);
    if (gone != NULL) {
        // 锁外回调：Java 侧要拿 BProcessManager 的锁回收子孙记录。
        gone(pid);
    }
}

// ------------------------------------------------------------------
// 公共接口
// ------------------------------------------------------------------

void box_link_service_set_resolver(box_link_service_client_resolver_t client_resolver,
                                   box_link_service_config_resolver_t config_resolver) {
    link_service_state_t *s = state();
    pthread_mutex_lock(&s->mutex);
    s->client_resolver = client_resolver;
    s->config_resolver = config_resolver;
    pthread_mutex_unlock(&s->mutex);
}

void box_link_service_set_vpid_resolver(box_link_service_vpid_resolver_t vpid_resolver) {
    link_service_state_t *s = state();
    pthread_mutex_lock(&s->mutex);
    s->vpid_resolver = vpid_resolver;
    pthread_mutex_unlock(&s->mutex);
}

void box_link_service_set_child_resolver(box_link_service_child_resolver_t child_resolver) {
    link_service_state_t *s = state();
    pthread_mutex_lock(&s->mutex);
    s->child_resolver = child_resolver;
    pthread_mutex_unlock(&s->mutex);
}

void box_link_service_set_client_gone(box_link_service_client_gone_t client_gone) {
    link_service_state_t *s = state();
    pthread_mutex_lock(&s->mutex);
    s->client_gone = client_gone;
    pthread_mutex_unlock(&s->mutex);
}

bool box_link_service_socket_start(uint32_t uid) {
    if (!box_link_server_start(uid, &link_service_dispatch)) {
        return false;
    }
    box_link_server_set_peer_gone(&link_service_peer_gone);
    return true;
}

size_t box_link_service_client_count(void) {
    link_service_state_t *s = state();
    pthread_mutex_lock(&s->mutex);
    const size_t count = s->client_count;
    pthread_mutex_unlock(&s->mutex);
    return count;
}

size_t box_link_service_snapshot_clients(box_link_client_info_t *out, size_t capacity) {
    link_service_state_t *s = state();
    pthread_mutex_lock(&s->mutex);
    const size_t total = s->client_count;
    if (out != NULL) {
        const size_t limit = total < capacity ? total : capacity;
        for (size_t i = 0; i < limit; ++i) {
            client_copy(&out[i], &s->clients[i].info);
        }
    }
    pthread_mutex_unlock(&s->mutex);
    return total;
}

// C: 旧的 service_set_library_sets 用 std::vector<int32_t> targets 收 pid；
//    这里用 malloc 出来的 int32_t 数组，分配失败就退化成「只记住、不广播」
//    （LOGW 提示），不会误报送达数。
static size_t snapshot_pids_locked(link_service_state_t *s, int32_t **out_pids) {
    *out_pids = NULL;
    if (s->client_count == 0) {
        return 0;
    }
    int32_t *pids = (int32_t *) malloc(s->client_count * sizeof(*pids));
    if (pids == NULL) {
        LOGW("link: out of memory snapshotting %zu client pids", s->client_count);
        return 0;
    }
    for (size_t i = 0; i < s->client_count; ++i) {
        pids[i] = s->clients[i].info.pid;
    }
    *out_pids = pids;
    return s->client_count;
}

size_t box_link_service_set_library_sets(const box_config_library_sets_t *sets) {
    if (sets == NULL) {
        return 0;
    }
    link_service_state_t *s = state();
    int32_t *targets = NULL;
    size_t target_count = 0;
    pthread_mutex_lock(&s->mutex);
    // 整份替换（五桶各由自己的 has_* 标志决定是否覆盖）。
    merge_library_sets(&s->library_sets, sets);
    target_count = snapshot_pids_locked(s, &targets);
    pthread_mutex_unlock(&s->mutex);
    size_t delivered = 0;
    for (size_t i = 0; i < target_count; ++i) {
        if (push_library_sets_to(targets[i], sets)) {
            ++delivered;
        } else {
            LOGW("link: unable to push the framework library sets to pid=%d", targets[i]);
        }
    }
    free(targets);
    return delivered;
}

size_t box_link_service_set_hidden_libraries(const box_name_list_t *libraries) {
    if (libraries == NULL) {
        return 0;
    }
    link_service_state_t *s = state();
    int32_t *targets = NULL;
    size_t target_count = 0;
    pthread_mutex_lock(&s->mutex);
    s->library_sets.has_hidden = true;
    name_list_assign(&s->library_sets.hidden, libraries);
    target_count = snapshot_pids_locked(s, &targets);
    pthread_mutex_unlock(&s->mutex);
    size_t delivered = 0;
    for (size_t i = 0; i < target_count; ++i) {
        if (push_hidden_to(targets[i], libraries)) {
            ++delivered;
        } else {
            LOGW("link: unable to push the hidden list to pid=%d", targets[i]);
        }
    }
    free(targets);
    return delivered;
}

size_t box_link_service_set_remote_config(const box_link_remote_config_t *config) {
    if (config == NULL) {
        return 0;
    }
    link_service_state_t *s = state();
    // 三步都必须分开做：
    //   1. 锁内只记录兜底值并抓一份 (pid, 身份) 快照；
    //   2. 锁外算每个进程的配置 —— config_for 会再取同一把锁，也会回调 Java
    //      （BProcessManager 里还有它自己的锁），持锁调用必然自锁；
    //   3. 锁内把算好的配置写回注册表，锁外逐个推送。
    typedef struct link_service_config_target {
        int32_t pid;
        box_link_remote_config_t config;
    } link_service_config_target_t;

    bool use_resolver = false;
    int32_t *snapshot_pids = NULL;
    box_link_client_info_t *snapshot_infos = NULL;
    size_t snapshot_count = 0;
    pthread_mutex_lock(&s->mutex);
    remote_config_copy(&s->fallback_config, config);
    s->has_fallback_config = true;
    use_resolver = s->config_resolver != NULL;
    if (s->client_count > 0) {
        snapshot_pids = (int32_t *) malloc(s->client_count * sizeof(*snapshot_pids));
        snapshot_infos =
                (box_link_client_info_t *) malloc(s->client_count * sizeof(*snapshot_infos));
        if (snapshot_pids == NULL || snapshot_infos == NULL) {
            free(snapshot_pids);
            free(snapshot_infos);
            snapshot_pids = NULL;
            snapshot_infos = NULL;
            LOGW("link: out of memory snapshotting %zu clients for the config push",
                 s->client_count);
        } else {
            snapshot_count = s->client_count;
            for (size_t i = 0; i < snapshot_count; ++i) {
                snapshot_pids[i] = s->clients[i].info.pid;
                client_copy(&snapshot_infos[i], &s->clients[i].info);
            }
        }
    }
    pthread_mutex_unlock(&s->mutex);

    size_t target_count = 0;
    link_service_config_target_t *targets = NULL;
    if (snapshot_count > 0) {
        targets = (link_service_config_target_t *) malloc(snapshot_count * sizeof(*targets));
        if (targets == NULL) {
            LOGW("link: out of memory building the config push list");
            free(snapshot_pids);
            free(snapshot_infos);
            return 0;
        }
        for (size_t i = 0; i < snapshot_count; ++i) {
            targets[i].pid = snapshot_pids[i];
            if (use_resolver) {
                config_for(&targets[i].config, &snapshot_infos[i]);
            } else {
                remote_config_copy(&targets[i].config, config);
            }
        }
        target_count = snapshot_count;
    }
    free(snapshot_pids);
    free(snapshot_infos);

    if (target_count > 0) {
        pthread_mutex_lock(&s->mutex);
        for (size_t i = 0; i < target_count; ++i) {
            link_service_client_t *client = find_client_locked(s, targets[i].pid);
            if (client != NULL) {
                remote_config_copy(&client->config, &targets[i].config);
            }
        }
        pthread_mutex_unlock(&s->mutex);
    }

    size_t delivered = 0;
    for (size_t i = 0; i < target_count; ++i) {
        if (push_config_to(targets[i].pid, &targets[i].config)) {
            ++delivered;
        } else {
            LOGW("link: unable to push the config to pid=%d", targets[i].pid);
        }
    }
    free(targets);
    return delivered;
}

size_t box_link_service_quit(int32_t pid) {
    link_service_state_t *s = state();
    // C: 旧的 targets 是 Client 副本（push_quit_to 只用得到 info.pid），这里直接收 pid。
    int32_t *targets = NULL;
    size_t target_count = 0;
    pthread_mutex_lock(&s->mutex);
    if (s->client_count > 0) {
        targets = (int32_t *) malloc(s->client_count * sizeof(*targets));
        if (targets == NULL) {
            LOGW("link: out of memory snapshotting %zu clients for the quit broadcast",
                 s->client_count);
        } else {
            for (size_t i = 0; i < s->client_count; ++i) {
                if (pid <= 0 || s->clients[i].info.pid == pid) {
                    targets[target_count] = s->clients[i].info.pid;
                    ++target_count;
                }
            }
        }
    }
    pthread_mutex_unlock(&s->mutex);

    size_t delivered = 0;
    for (size_t i = 0; i < target_count; ++i) {
        link_service_client_t client;
        box_link_client_info_init(&client.info);
        box_link_remote_config_init(&client.config);
        client.inbox = NULL;
        client.outbox = NULL;
        client.outbox_sent = false;
        client.info.pid = targets[i];
        if (push_quit_to(&client)) {
            ++delivered;
        } else {
            LOGW("link: unable to ask pid=%d to quit", client.info.pid);
        }
    }
    free(targets);
    return delivered;
}

bool box_link_service_invoke_client(int32_t pid, int32_t function_id, const uint8_t *data,
                                    size_t size, box_buf_t *reply) {
    if (pid <= 0 || !box_link_server_has_peer(pid)) {
        return false;
    }
    return invoke_client(pid, function_id, data, size, reply);
}

void box_link_service_shutdown(void) {
    // 先停监听（它会在锁外回调 on_peer_gone），再清注册表。
    box_link_server_stop();
    link_service_state_t *s = state();
    link_service_client_t *removed = NULL;
    size_t removed_count = 0;
    pthread_mutex_lock(&s->mutex);
    // C: 旧的 `removed.swap(s.clients)` 把容器整个换出去；这里把数组指针搬走，
    //    capacity 一并归零（保持「下一次注册会重新分配」的行为）。
    removed = s->clients;
    removed_count = s->client_count;
    s->clients = NULL;
    s->client_count = 0;
    s->client_capacity = 0;
    pthread_mutex_unlock(&s->mutex);

    for (size_t i = 0; i < removed_count; ++i) {
        release_regions(&removed[i]);
    }
    free(removed);
}
