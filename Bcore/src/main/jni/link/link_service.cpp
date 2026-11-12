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

#include "link_service.h"

#include <errno.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "config/framework_config.h"
#include "link_ancestry.h"
#include "link_registry.h"
#include "link_shm.h"
#include "link_socket.h"
#include "link_wire.h"
#include "log.h"

namespace box::link
{
    namespace
    {

        // 一个已注册的进程。数据面两个方向各一块共享内存：
        //   inbox  —— 对端（客户端）的发送区，我们只读映射，用来取函数调用的载荷；
        //   outbox —— 我们自己的发送区，把 fd 交给对端后由对端只读映射。
        // 建不起来时（老设备没有 memfd/ashmem）两个都是 nullptr，全部走内联。
        struct Client
        {
            ClientInfo info{};
            RemoteConfig config{};
            shm::Region *inbox = nullptr;
            shm::Region *outbox = nullptr;
            // 是否已经把 outbox 的 fd 交给对端。只在首次发起大载荷调用时懒做。
            bool outbox_sent = false;
        };

        struct State
        {
            std::mutex mutex;
            // 保护两块环形区的读写。数据面是「单生产者单消费者」设计的，但同一块
            // 发送区其实有两个写者 —— 我们这个进程的主动调用，以及我们处理对端
            // 请求时写回包 —— 所以必须串行化。
            //
            // 加锁顺序固定为 mutex → region_mutex（绝不反过来），因此不会死锁；
            // 也绝不在持有 region_mutex 时发 socket 请求。
            std::mutex region_mutex;
            std::vector<Client> clients;
            // 框架自有 native 制品的整份名单（隐藏 / 自身 / shim / 自有目录 / 探针）。
            // 注册回包与运行期下发都用它；各桶的 has_* 标志表示「这一桶是否已下发」。
            box::config::LibrarySets library_sets;
            RemoteConfig fallback_config{};
            bool has_fallback_config = false;
            ClientResolver client_resolver = nullptr;
            ConfigResolver config_resolver = nullptr;
            VpidResolver vpid_resolver = nullptr;
            ChildResolver child_resolver = nullptr;
            ClientGone client_gone = nullptr;
        };

        // 容器 heap-new 且不析构：本库在宿主进程里只活一份，进程退出由内核回收。
        State &state()
        {
            static State *instance = new State();
            return *instance;
        }

        // vpid → 完整身份 + 运行期配置。成功时 info/config 都填好（pid/uid 仍由调用方
        // 以内核 SO_PEERCRED 为准覆盖）。解析器必须在锁外调用：它会回调 Java
        // （BProcessManager），持锁调用必然自锁。
        bool resolve_client_by_vpid(int32_t vpid, ClientInfo *info, RemoteConfig *config)
        {
            if (vpid < 0 || info == nullptr || config == nullptr)
            {
                return false;
            }

            VpidResolver resolver = nullptr;
            {
                std::lock_guard<std::mutex> lock(state().mutex);
                resolver = state().vpid_resolver;
            }
            if (resolver == nullptr)
            {
                return false;
            }

            ClientInfo resolved{};
            RemoteConfig computed{};
            if (!resolver(vpid, &resolved, &computed))
            {
                return false;
            }
            resolved.vpid = vpid;
            *info = resolved;
            *config = computed;
            return true;
        }

        // 扫描已注册表里第一条匹配的 pid（仅用于按 pid 回退时判断重复注册）。
        bool is_registered_pid(int32_t pid, void *context)
        {
            (void) context;
            State &s = state();
            std::lock_guard<std::mutex> lock(s.mutex);
            for (const Client &client : s.clients)
            {
                if (client.info.pid == pid)
                {
                    return true;
                }
            }
            return false;
        }

        // 把 incoming 里带 has_* 标志的桶覆盖到 target 上（其余桶保留）。
        // 语义与客户端侧的 config::publish 一致：没有标志 = 不动，有标志 = 整份替换。
        void merge_library_sets(box::config::LibrarySets *target,
                               const box::config::LibrarySets &incoming)
        {
            if (target == nullptr)
            {
                return;
            }
            if (incoming.has_hidden)
            {
                target->has_hidden = true;
                target->hidden = incoming.hidden;
            }
            if (incoming.has_self)
            {
                target->has_self = true;
                target->self = incoming.self;
            }
            if (incoming.has_shim)
            {
                target->has_shim = true;
                target->shim = incoming.shim;
            }
            if (incoming.has_directories)
            {
                target->has_directories = true;
                target->directories = incoming.directories;
            }
        }

        // 给一个身份算运行时配置：优先解析器，其次兜底值。
        RemoteConfig config_for(const ClientInfo &info)
        {
            State &s = state();
            ConfigResolver resolver = nullptr;
            RemoteConfig fallback{};
            bool has_fallback = false;
            {
                std::lock_guard<std::mutex> lock(s.mutex);
                resolver = s.config_resolver;
                fallback = s.fallback_config;
                has_fallback = s.has_fallback_config;
            }
            if (resolver != nullptr)
            {
                RemoteConfig computed{};
                if (resolver(info, &computed))
                {
                    return computed;
                }
            }
            return has_fallback ? fallback : RemoteConfig{};
        }

        // pid → 身份。返回 false 表示这个 pid 不属于任何虚拟应用。
        bool resolve_client(int32_t pid, const ClientInfo *reported, ClientInfo *out)
        {
            ClientInfo info{};
            info.pid = pid;

            ClientResolver resolver = nullptr;
            {
                std::lock_guard<std::mutex> lock(state().mutex);
                resolver = state().client_resolver;
            }
            if (resolver != nullptr)
            {
                ClientInfo from_resolver{};
                if (resolver(pid, &from_resolver))
                {
                    // pid 以内核给的为准，其余字段用解析器的（它可能比 pid 更早
                    // 记录下这个进程的身份）。
                    from_resolver.pid = pid;
                    *out = from_resolver;
                    return true;
                }
            }

            // 客户端自报：ART 进程在 Java 起来之后知道自己是谁（ClientConfig），
            // 由它自己上报比沿父链猜更准。pid 仍然以内核为准。
            if (reported != nullptr && reported->processName[0] != '\0')
            {
                ClientInfo from_client = *reported;
                from_client.pid = pid;
                *out = from_client;
                return true;
            }

            // 最后一条路：沿 ppid 链找已经注册过的虚拟进程祖先。exec 出来的
            // `ls` / `sh` 与 fork 出来的子进程都在这里归属。
            int32_t ancestor = -1;
            if (ancestry::find_ancestor(pid, &is_registered_pid, nullptr, &ancestor))
            {
                State &s = state();
                std::lock_guard<std::mutex> lock(s.mutex);
                for (const Client &client : s.clients)
                {
                    if (client.info.pid != ancestor)
                    {
                        continue;
                    }
                    ClientInfo inherited = client.info;
                    // pid 与进程名必须换成自己的：它不是为了继承身份，而是为了
                    // 继承"属于哪个虚拟应用"。祖先的 vpid 就是这个进程的 parentVpid。
                    inherited.pid = pid;
                    inherited.parentVpid = client.info.vpid;
                    inherited.vpid = kRootParentVpid;
                    inherited.processName[0] = '\0';
                    *out = inherited;
                    return true;
                }
            }
            return false;
        }

        void release_regions(Client &client)
        {
            shm::destroy(client.inbox);
            shm::destroy(client.outbox);
            client.inbox = nullptr;
            client.outbox = nullptr;
            client.outbox_sent = false;
        }

        // ------------------------------------------------------------------
        // 下发（都在非读线程上调用：server_request 是同步的）
        // ------------------------------------------------------------------

        bool push_library_sets_to(int32_t pid, const box::config::LibrarySets &sets)
        {
            wire::Writer writer;
            writer.library_sets(sets);
            std::vector<uint8_t> reply;
            if (!sock::server_request(pid, kSockSetLibrarySets, writer.data(), &reply))
            {
                return false;
            }
            wire::Reader reader(reply.data(), reply.size());
            int32_t result = kErrRemote;
            return reader.i32(&result) && result == kOk;
        }

        bool push_hidden_to(int32_t pid, const std::vector<std::string> &libraries)
        {
            wire::Writer writer;
            writer.strings(libraries);
            std::vector<uint8_t> reply;
            if (!sock::server_request(pid, kSockSetHiddenLibraries, writer.data(), &reply))
            {
                return false;
            }
            wire::Reader reader(reply.data(), reply.size());
            int32_t result = kErrRemote;
            return reader.i32(&result) && result == kOk;
        }

        bool push_config_to(int32_t pid, const RemoteConfig &config)
        {
            wire::Writer writer;
            writer.remote_config(config);
            std::vector<uint8_t> reply;
            if (!sock::server_request(pid, kSockSetClientConfig, writer.data(), &reply))
            {
                return false;
            }
            wire::Reader reader(reply.data(), reply.size());
            int32_t result = kErrRemote;
            return reader.i32(&result) && result == kOk;
        }

        bool push_quit_to(const Client &client)
        {
            // 单播，且不等回包：对端收到后立刻安排 SIGKILL，回包可能是最后一条
            // 能被写出的消息 —— 用长超时等它没有意义。
            wire::Writer writer;
            std::vector<uint8_t> reply;
            return sock::server_request(client.info.pid, kSockQuit, writer.data(), &reply, 200);
        }

        // 把我们的发送区 fd 交给对端（懒做）。**必须在注册表锁外调用**：这是一次
        // 同步请求，对端要 mmap 完才回包，持锁跑它会把整张注册表堵住。
        bool hand_outbox_to(int32_t pid, shm::Region *region)
        {
            std::vector<uint8_t> reply;
            if (!sock::server_send_fd(pid, kSockAttachRegion, {}, shm::fd_of(region), &reply, 300))
            {
                return false;
            }
            wire::Reader reader(reply.data(), reply.size());
            int32_t result = kErrRemote;
            return reader.i32(&result) && result == kOk;
        }

        // 取（必要时创建）某个进程的服务端发送区。只在锁内调用，不做 IO。
        shm::Region *outbox_for_locked(Client &client)
        {
            if (client.outbox == nullptr)
            {
                client.outbox = shm::create();
            }
            return client.outbox;
        }

        // 反向调用客户端的一个函数。大载荷走共享内存。
        //
        // 锁只能一段一段拿：注册表的锁在「发同步请求」期间绝不能持有（对端回包要
        // 先由另一条线程处理，而那条线程可能要拿同一把锁）。
        bool invoke_client(int32_t pid, int32_t function_id, const uint8_t *data, size_t size,
                           std::vector<uint8_t> *reply)
        {
            State &s = state();

            // 1. 找到目标并准备发送区（纯本地，锁内）。
            shm::Region *outbox = nullptr;
            bool need_hand = false;
            bool can_use_region = false;
            {
                std::lock_guard<std::mutex> lock(s.mutex);
                for (Client &client : s.clients)
                {
                    if (client.info.pid != pid)
                    {
                        continue;
                    }
                    if (size > kInlineLimit)
                    {
                        outbox = outbox_for_locked(client);
                        need_hand = outbox != nullptr && !client.outbox_sent;
                        can_use_region = outbox != nullptr;
                    }
                    break;
                }
            }
            if (size > kInlineLimit && !can_use_region)
            {
                if (size > kMaxPayload)
                {
                    LOGW("link: payload of %zu bytes exceeds the limit (%zu)", size, kMaxPayload);
                    return false;
                }
                // 建不起共享内存：退回全内联，功能不受影响。
            }

            // 2. 首次需要时把发送区交给对端（锁外，同步请求）。
            bool used_region = false;
            if (need_hand)
            {
                if (hand_outbox_to(pid, outbox))
                {
                    std::lock_guard<std::mutex> lock(s.mutex);
                    for (Client &client : s.clients)
                    {
                        if (client.info.pid == pid)
                        {
                            client.outbox_sent = true;
                            break;
                        }
                    }
                }
                else
                {
                    LOGW("link: unable to hand the shared region to pid=%d; "
                         "sending the payload inline",
                         pid);
                }
            }
            if (can_use_region)
            {
                std::lock_guard<std::mutex> lock(s.region_mutex);
                used_region = shm::write_record(outbox, data, size);
            }

            wire::Writer writer;
            writer.i32(function_id);
            writer.i32(used_region ? 1 : 0);
            if (used_region)
            {
                writer.i32(static_cast<int32_t>(size));
            }
            else
            {
                writer.bytes(data, size);
            }

            std::vector<uint8_t> reply_body;
            if (!sock::server_request(pid, kSockInvoke, writer.data(), &reply_body))
            {
                return false;
            }
            wire::Reader reader(reply_body.data(), reply_body.size());
            int32_t status = kErrRemote;
            if (!reader.i32(&status) || status != kOk)
            {
                return false;
            }
            int32_t reply_region = 0;
            if (!reader.i32(&reply_region))
            {
                return false;
            }
            std::vector<uint8_t> payload;
            if (reply_region != 0)
            {
                int32_t length = 0;
                if (!reader.i32(&length) || length < 0 ||
                    static_cast<size_t>(length) > kMaxPayload)
                {
                    return false;
                }
                bool matched = false;
                {
                    std::lock_guard<std::mutex> lock(s.mutex);
                    std::lock_guard<std::mutex> region_lock(s.region_mutex);
                    for (Client &client : s.clients)
                    {
                        if (client.info.pid != pid)
                        {
                            continue;
                        }
                        matched = shm::read_record(client.inbox, &payload) &&
                                  payload.size() == static_cast<size_t>(length);
                        break;
                    }
                }
                if (!matched)
                {
                    LOGW("link: the shared region record of pid=%d does not match the "
                         "declared length",
                         pid);
                    return false;
                }
            }
            else if (!reader.bytes(&payload, kMaxPayload))
            {
                return false;
            }
            if (reply != nullptr)
            {
                *reply = std::move(payload);
            }
            return true;
        }

        // ------------------------------------------------------------------
        // 注册
        // ------------------------------------------------------------------

        // 装进注册表（按 pid 覆盖旧记录）。返回 false 表示注册表已满。
        bool attach_locked(State &s, ClientInfo info, RemoteConfig config)
        {
            for (Client &client : s.clients)
            {
                if (client.info.pid == info.pid)
                {
                    // 重连：保留数据面（inbox/outbox 仍然有效），只更新身份与配置。
                    client.info = info;
                    client.config = config;
                    return true;
                }
            }
            if (s.clients.size() >= kMaxRegisteredClients)
            {
                return false;
            }
            Client client;
            client.info = info;
            client.config = config;
            s.clients.push_back(std::move(client));
            return true;
        }

        // 注册请求的处理。**运行在对方连接的读线程上**，因此这里只能发回包，
        // 不能再用这条连接发任何同步请求。
        bool handle_register(int32_t peer_pid, const uint8_t *body, size_t size,
                             std::vector<uint8_t> *reply)
        {
            wire::Reader reader(body, size);
            int32_t version = 0;
            int32_t vpid = -1;
            int32_t is_child = 0;
            if (!reader.i32(&version) || !reader.i32(&vpid) || !reader.i32(&is_child))
            {
                return false;
            }
            if (version != kProtocolVersion)
            {
                LOGW("link: pid=%d speaks protocol %d, expected %d", peer_pid, version,
                     kProtocolVersion);
                wire::Writer writer;
                writer.i32(kErrVersion);
                *reply = std::move(writer.data());
                return true;
            }

            ClientInfo info{};
            RemoteConfig config{};
            if (is_child != 0)
            {
                // 客户端报的是**父进程**的 vpid：它自己还没有 vpid。由 Java 侧从子
                // 进程池里分配一个、登记一条子孙记录，并把生成的 clientconfig 回给
                // 它 —— 这就是「自 vmpreload 来的进程提供父 vpid」那一侧的落点。
                ChildResolver resolver = nullptr;
                {
                    std::lock_guard<std::mutex> lock(state().mutex);
                    resolver = state().child_resolver;
                }
                if (resolver == nullptr || vpid < 0)
                {
                    wire::Writer writer;
                    writer.i32(kErrPermission);
                    *reply = std::move(writer.data());
                    return true;
                }
                // 解析器必须锁外调用：它会回调 Java（BProcessManager.createChildProcess）。
                if (!resolver(vpid, peer_pid, &info, &config))
                {
                    wire::Writer writer;
                    writer.i32(kErrPermission);
                    *reply = std::move(writer.data());
                    return true;
                }
            }
            else
            {
                // 首选按 vpid 一次性拿全（Java 解析器里查 BProcessManager）。解析器
                // 必须锁外调用 —— 它会回调 Java，持锁必然自锁。
                bool resolved = resolve_client_by_vpid(vpid, &info, &config);
                if (!resolved)
                {
                    // 回退：按 pid 的三级解析 + 兜底配置（兼容 vpid 未知 / 解析器未装）。
                    if (!resolve_client(peer_pid, nullptr, &info))
                    {
                        // 认不出：可能是宿主自己的辅助进程，也可能是 vpid 还没被告诉的
                        // 访客进程。客户端会放慢重试。
                        wire::Writer writer;
                        writer.i32(kErrPermission);
                        *reply = std::move(writer.data());
                        return true;
                    }
                    config = config_for(info);
                }
                if (info.vpid < 0 && info.parentVpid >= 0)
                {
                    // 三级解析的最后一级（沿 ppid 链找到已注册的祖先）只能给出「属于
                    // 哪个虚拟应用」，给不出本进程自己的 vpid。这种情况同样要走子
                    // 进程分配：报的是祖先的 vpid，拿回来的是自己的。
                    ChildResolver resolver = nullptr;
                    {
                        std::lock_guard<std::mutex> lock(state().mutex);
                        resolver = state().child_resolver;
                    }
                    if (resolver != nullptr)
                    {
                        ClientInfo child{};
                        RemoteConfig child_config{};
                        if (resolver(info.parentVpid, peer_pid, &child, &child_config))
                        {
                            info = child;
                            config = child_config;
                        }
                    }
                }
                else if (vpid >= 0)
                {
                    // 客户报的就是自己的 vpid。parentVpid 交给解析器定：虚拟应用主进程
                    // 是 -1（ClientInfo 的默认值），子孙进程重新注册时则由 Java 侧那条
                    // 记录给出真实父 vpid —— 这里不能一律写 -1，否则会把它抹掉。
                    info.vpid = vpid;
                    config.vpid = vpid;
                }
            }

            // pid 始终以内核 SO_PEERCRED 为准（子孙进程那条路上 info.vpid/parentVpid
            // 都是 Java 侧刚分配的结果，绝不能覆盖）。
            info.pid = peer_pid;

            box::config::LibrarySets sets;
            bool reject_full = false;
            {
                State &s = state();
                std::lock_guard<std::mutex> lock(s.mutex);
                if (!attach_locked(s, info, config))
                {
                    reject_full = true;
                }
                if (!reject_full)
                {
                    sets = s.library_sets;
                }
            }

            wire::Writer writer;
            if (reject_full)
            {
                LOGW("link: the registry is full (%zu clients); rejecting pid=%d",
                     static_cast<size_t>(kMaxRegisteredClients), peer_pid);
                writer.i32(kErrTooLarge);
                *reply = std::move(writer.data());
                return true;
            }

            writer.i32(kOk);
            writer.client_info(info);
            writer.i32(sets.empty() ? 0 : 1);
            writer.remote_config(config);
            if (!sets.empty())
            {
                writer.library_sets(sets);
            }
            *reply = std::move(writer.data());
            LOGI("link: pid=%d registered (%s, vpid=%d, parent=%d)", peer_pid,
                 info.processName[0] != '\0' ? info.processName : "inherited", info.vpid,
                 info.parentVpid);
            return true;
        }

        // 把对端交过来的发送区映射成该客户端的 inbox。
        bool handle_attach_region(int32_t peer_pid, int fd, std::vector<uint8_t> *reply)
        {
            if (fd < 0)
            {
                return false;
            }
            shm::Region *region = shm::attach(fd); // 成功时内部已 close(fd)
            if (region == nullptr)
            {
                close(fd);
                return false;
            }
            shm::Region *previous = nullptr;
            {
                State &s = state();
                std::lock_guard<std::mutex> lock(s.mutex);
                for (Client &client : s.clients)
                {
                    if (client.info.pid == peer_pid)
                    {
                        previous = client.inbox;
                        client.inbox = region;
                        region = nullptr;
                        break;
                    }
                }
            }
            if (region != nullptr)
            {
                // 这个 pid 还没注册（或者已经注销）：丢弃映射。
                shm::destroy(region);
            }
            shm::destroy(previous);

            wire::Writer writer;
            writer.i32(kOk);
            *reply = std::move(writer.data());
            return true;
        }

        // 反向调用：对端调用本进程注册的函数。
        bool handle_invoke(int32_t peer_pid, const uint8_t *body, size_t size,
                           std::vector<uint8_t> *reply)
        {
            wire::Reader reader(body, size);
            int32_t function_id = 0;
            int32_t use_region = 0;
            if (!reader.i32(&function_id) || !reader.i32(&use_region))
            {
                return false;
            }
            std::vector<uint8_t> payload;
            if (use_region != 0)
            {
                int32_t length = 0;
                if (!reader.i32(&length) || length < 0 ||
                    static_cast<size_t>(length) > kMaxPayload)
                {
                    return false;
                }
                State &s = state();
                bool found = false;
                {
                    std::lock_guard<std::mutex> lock(s.mutex);
                    std::lock_guard<std::mutex> region_lock(s.region_mutex);
                    for (Client &client : s.clients)
                    {
                        if (client.info.pid == peer_pid)
                        {
                            found = shm::read_record(client.inbox, &payload) &&
                                    payload.size() == static_cast<size_t>(length);
                            break;
                        }
                    }
                }
                if (!found)
                {
                    wire::Writer writer;
                    writer.i32(kErrRemote);
                    writer.i32(0);
                    *reply = std::move(writer.data());
                    return true;
                }
            }
            else if (!reader.bytes(&payload, kMaxPayload))
            {
                return false;
            }

            std::vector<uint8_t> result;
            wire::Writer writer;
            if (!dispatch_handler(function_id, payload.data(), payload.size(), &result))
            {
                writer.i32(kErrRemote);
                writer.i32(0);
                *reply = std::move(writer.data());
                return true;
            }

            // 回包优先走共享内存（对端已经把自己的发送区交过来了，我们写进去让
            // 它读）；超限退回内联。
            bool reply_region = false;
            if (result.size() > kInlineLimit)
            {
                State &s = state();
                std::lock_guard<std::mutex> lock(s.mutex);
                std::lock_guard<std::mutex> region_lock(s.region_mutex);
                for (Client &client : s.clients)
                {
                    if (client.info.pid == peer_pid &&
                        client.outbox != nullptr)
                    {
                        reply_region =
                                shm::write_record(client.outbox, result.data(), result.size());
                        break;
                    }
                }
            }
            writer.i32(kOk);
            if (reply_region)
            {
                writer.i32(1);
                writer.i32(static_cast<int32_t>(result.size()));
            }
            else if (result.size() > kMaxPayload)
            {
                LOGW("link: handler %d produced %zu bytes (limit %zu); rejected", function_id,
                     result.size(), kMaxPayload);
                return false;
            }
            else
            {
                writer.i32(0);
                writer.bytes(result);
            }
            *reply = std::move(writer.data());
            return true;
        }

        bool dispatch(int32_t peer_pid, uint32_t code, const uint8_t *body, size_t size, int fd,
                      std::vector<uint8_t> *reply)
        {
            switch (code)
            {
                case kSockRegister:
                    // 身份里的 uid 不再参与协议：虚拟进程真身一律以宿主 uid 运行，
                    // socket 层 accept 时已用 SO_PEERCRED 校验过同 uid。
                    return handle_register(peer_pid, body, size, reply);
                case kSockAttachRegion:
                    return handle_attach_region(peer_pid, fd, reply);
                case kSockInvoke:
                    return handle_invoke(peer_pid, body, size, reply);
                case kSockSetHiddenLibraries:
                case kSockSetLibrarySets:
                    // 只接受服务端下发的方向；客户端不该发这两个。
                    return false;
                default:
                    break;
            }
            return false;
        }

        void on_peer_gone(int32_t pid)
        {
            State &s = state();
            std::vector<Client> removed;
            {
                std::lock_guard<std::mutex> lock(s.mutex);
                for (auto it = s.clients.begin(); it != s.clients.end();)
                {
                    if (it->info.pid == pid)
                    {
                        removed.push_back(std::move(*it));
                        it = s.clients.erase(it);
                    }
                    else
                    {
                        ++it;
                    }
                }
            }
            for (Client &client : removed)
            {
                release_regions(client);
            }
            if (removed.empty())
            {
                return;
            }
            ClientGone gone = nullptr;
            {
                std::lock_guard<std::mutex> lock(s.mutex);
                gone = s.client_gone;
            }
            if (gone != nullptr)
            {
                // 锁外回调：Java 侧要拿 BProcessManager 的锁回收子孙记录。
                gone(pid);
            }
        }

    } // namespace

    void service_set_resolver(ClientResolver client_resolver, ConfigResolver config_resolver)
    {
        State &s = state();
        std::lock_guard<std::mutex> lock(s.mutex);
        s.client_resolver = client_resolver;
        s.config_resolver = config_resolver;
    }

    void service_set_vpid_resolver(VpidResolver vpid_resolver)
    {
        State &s = state();
        std::lock_guard<std::mutex> lock(s.mutex);
        s.vpid_resolver = vpid_resolver;
    }

    void service_set_child_resolver(ChildResolver child_resolver)
    {
        State &s = state();
        std::lock_guard<std::mutex> lock(s.mutex);
        s.child_resolver = child_resolver;
    }

    void service_set_client_gone(ClientGone client_gone)
    {
        State &s = state();
        std::lock_guard<std::mutex> lock(s.mutex);
        s.client_gone = client_gone;
    }

    bool service_socket_start(uint32_t uid)
    {
        if (!sock::server_start(uid, &dispatch))
        {
            return false;
        }
        sock::server_set_peer_gone(&on_peer_gone);
        return true;
    }

    size_t service_client_count()
    {
        State &s = state();
        std::lock_guard<std::mutex> lock(s.mutex);
        return s.clients.size();
    }

    std::vector<ClientInfo> service_clients()
    {
        State &s = state();
        std::lock_guard<std::mutex> lock(s.mutex);
        std::vector<ClientInfo> result;
        result.reserve(s.clients.size());
        for (const Client &client : s.clients)
        {
            result.push_back(client.info);
        }
        return result;
    }

    size_t service_set_library_sets(const box::config::LibrarySets &sets)
    {
        State &s = state();
        std::vector<int32_t> targets;
        {
            std::lock_guard<std::mutex> lock(s.mutex);
            // 整份替换（五桶各由自己的 has_* 标志决定是否覆盖）。
            merge_library_sets(&s.library_sets, sets);
            targets.reserve(s.clients.size());
            for (const Client &client : s.clients)
            {
                targets.push_back(client.info.pid);
            }
        }
        size_t delivered = 0;
        for (int32_t pid : targets)
        {
            if (push_library_sets_to(pid, sets))
            {
                ++delivered;
            }
            else
            {
                LOGW("link: unable to push the framework library sets to pid=%d", pid);
            }
        }
        return delivered;
    }

    size_t service_set_hidden_libraries(const std::vector<std::string> &libraries)
    {
        State &s = state();
        std::vector<int32_t> targets;
        {
            std::lock_guard<std::mutex> lock(s.mutex);
            s.library_sets.has_hidden = true;
            s.library_sets.hidden = libraries;
            targets.reserve(s.clients.size());
            for (const Client &client : s.clients)
            {
                targets.push_back(client.info.pid);
            }
        }
        size_t delivered = 0;
        for (int32_t pid : targets)
        {
            if (push_hidden_to(pid, libraries))
            {
                ++delivered;
            }
            else
            {
                LOGW("link: unable to push the hidden list to pid=%d", pid);
            }
        }
        return delivered;
    }

    size_t service_set_remote_config(const RemoteConfig &config)
    {
        State &s = state();
        // 三步都必须分开做：
        //   1. 锁内只记录兜底值并抓一份 (pid, 身份) 快照；
        //   2. 锁外算每个进程的配置 —— config_for 会再取同一把锁，也会回调 Java
        //      （BProcessManager 里还有它自己的锁），持锁调用必然自锁；
        //   3. 锁内把算好的配置写回注册表，锁外逐个推送。
        bool use_resolver = false;
        std::vector<std::pair<int32_t, ClientInfo>> snapshot;
        {
            std::lock_guard<std::mutex> lock(s.mutex);
            s.fallback_config = config;
            s.has_fallback_config = true;
            use_resolver = s.config_resolver != nullptr;
            snapshot.reserve(s.clients.size());
            for (const Client &client : s.clients)
            {
                snapshot.emplace_back(client.info.pid, client.info);
            }
        }

        std::vector<std::pair<int32_t, RemoteConfig>> targets;
        targets.reserve(snapshot.size());
        for (const auto &entry : snapshot)
        {
            targets.emplace_back(entry.first, use_resolver ? config_for(entry.second) : config);
        }

        {
            std::lock_guard<std::mutex> lock(s.mutex);
            for (const auto &entry : targets)
            {
                for (Client &client : s.clients)
                {
                    if (client.info.pid == entry.first)
                    {
                        client.config = entry.second;
                        break;
                    }
                }
            }
        }

        size_t delivered = 0;
        for (const auto &entry : targets)
        {
            if (push_config_to(entry.first, entry.second))
            {
                ++delivered;
            }
            else
            {
                LOGW("link: unable to push the config to pid=%d", entry.first);
            }
        }
        return delivered;
    }

    size_t service_quit(int32_t pid)
    {
        State &s = state();
        std::vector<Client> targets;
        {
            std::lock_guard<std::mutex> lock(s.mutex);
            for (const Client &client : s.clients)
            {
                if (pid <= 0 || client.info.pid == pid)
                {
                    targets.push_back(client);
                }
            }
        }
        size_t delivered = 0;
        for (const Client &client : targets)
        {
            if (push_quit_to(client))
            {
                ++delivered;
            }
            else
            {
                LOGW("link: unable to ask pid=%d to quit", client.info.pid);
            }
        }
        return delivered;
    }

    bool service_invoke_client(int32_t pid, int32_t function_id, const uint8_t *data, size_t size,
                               std::vector<uint8_t> *reply)
    {
        if (pid <= 0 || !sock::server_has_peer(pid))
        {
            return false;
        }
        return invoke_client(pid, function_id, data, size, reply);
    }

    void service_shutdown()
    {
        // 先停监听（它会在锁外回调 on_peer_gone），再清注册表。
        sock::server_stop();
        State &s = state();
        std::vector<Client> removed;
        {
            std::lock_guard<std::mutex> lock(s.mutex);
            removed.swap(s.clients);
        }
        for (Client &client : removed)
        {
            release_regions(client);
        }
    }

} // namespace box::link
