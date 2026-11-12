// 子进程侧的 link 端点实现。设计说明见 link_client.h。
//
// 这里只保留 socket 一条路径：控制面（注册 / 配置 / 自杀 / 下发名单）与数据面
// （函数调用的大载荷走共享内存）都在 socket 层上（link_socket.cpp / link_shm.cpp）。

#include "link_client.h"

#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <unistd.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "config/framework_config.h"
#include "io/redirect.h"
#include "link_hidden.h"
#include "link_registry.h"
#include "link_shm.h"
#include "link_socket.h"
#include "link_wire.h"
#include "log.h"
#include "vm_vpid.h"

namespace box::link
{
    namespace
    {

        // preload 里 link 模块阻塞等待 clientconfig 的上限。service 正常会在一两个
        // 往返内答复；超时只是兜底，绝不把进程永久卡在构造函数里。
        constexpr int kBootstrapWaitMs = 3000;

        // 本进程侧的状态。容器 heap-new 且不析构：本库会被 LD_PRELOAD 进访客进程，
        // 静态析构器在 fork 出来的子进程里重复执行会踩 bionic 的 FORTIFY（同
        // preload.cpp 的注释）。

        struct State
        {
            std::mutex mutex;
            // 保护两块环形区：主动调用（写 outbox）与应答对端请求（也写 outbox）可能
            // 并发，读 inbox 同理。加锁顺序固定为 mutex → region_mutex。
            std::mutex region_mutex;
            ClientInfo info{};
            RemoteConfig config{};
            std::atomic<int> hidden_count{0};
            // 数据面：本进程的发送区（对端只读映射它）与对端的发送区。
            shm::Region *outbox = nullptr;
            shm::Region *inbox = nullptr;
        };

        // fork 之后子进程必须换一份干净的 State：父进程的 socket 连接在服务端绑的
        // 是父进程 pid，子进程要用自己的身份重新连。用 pid 判断而不是 atfork ——
        // 状态是纯数据（没有后台线程持有它），惰性换掉就够了，而且这里绝不能 lock
        // 旧状态的互斥锁（旧锁可能被已经消失的线程持有）。
        std::atomic<State *> &state_slot()
        {
            static std::atomic<State *> *slot = new std::atomic<State *>(nullptr);
            return *slot;
        }

        std::atomic<int32_t> &state_pid()
        {
            static std::atomic<int32_t> *pid = new std::atomic<int32_t>(0);
            return *pid;
        }

        State &state()
        {
            const int32_t pid = static_cast<int32_t>(getpid());
            if (state_pid().load(std::memory_order_acquire) != pid)
            {
                std::atomic<State *> &slot = state_slot();
                State *old = slot.load(std::memory_order_acquire);
                auto *fresh = new State();
                if (old != nullptr)
                {
                    // 身份与配置是纯数据，可以继承；fork 出来的子进程和父进程运行
                    // 同一个虚拟应用，目录前缀当然相同。pid 换成自己的。
                    fresh->info = old->info;
                    fresh->info.pid = pid;
                    fresh->config = old->config;
                    fresh->hidden_count.store(old->hidden_count.load(std::memory_order_acquire),
                                              std::memory_order_release);
                    // 共享内存区属于父进程的连接，映射本身可以继续读，但服务端不
                    // 认识这个新 pid 的连接，注册时会重新协商，先丢掉。
                }
                slot.store(fresh, std::memory_order_release);
                state_pid().store(pid, std::memory_order_release);
            }
            return *state_slot().load(std::memory_order_acquire);
        }

        // ------------------------------------------------------------------
        // 动作实现（协议无关，作用于本进程）
        // ------------------------------------------------------------------

        void *quit_thread(void *)
        {
            // 先让回包写完再死：调用方（服务端）需要看到 kOk 才能区分"已受理"和
            // "连接都没建立"。100ms 足够一次本地 unix socket 往返。
            usleep(100 * 1000);
            kill(getpid(), SIGKILL);
            return nullptr;
        }

        void schedule_quit()
        {
            pthread_t thread;
            pthread_attr_t attr;
            pthread_attr_init(&attr);
            pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
            pthread_attr_setstacksize(&attr, 64 * 1024);
            const int result = pthread_create(&thread, &attr, &quit_thread, nullptr);
            pthread_attr_destroy(&attr);
            if (result != 0)
            {
                // 建不出线程就直接退，别把这个请求吞掉 —— 服务端以为已经杀了。
                _exit(0);
            }
        }

        void apply_remote_config(const RemoteConfig &config)
        {
            {
                State &current = state();
                std::lock_guard<std::mutex> lock(current.mutex);
                current.config = config;
            }
            // io 重定向的配置项各自判一遍：服务端可能只填了其中一部分（例如还没
            // 解析出包名的早期阶段），空字段不能覆盖已有的好值。
            if (config.userId >= 0)
            {
                box::io::set_redirect_user_id(config.userId);
            }
            if (config.vpid >= 0)
            {
                box::io::set_vpid(config.vpid);
            }
            if (config.internalPrefix[0] != '\0')
            {
                box::io::set_internal_directory_prefix(config.internalPrefix);
            }
            if (config.externalPrefix[0] != '\0')
            {
                box::io::set_external_directory_prefix(config.externalPrefix);
            }
            if (config.hostPackage[0] != '\0')
            {
                box::io::set_host_package_name(config.hostPackage);
            }
            box::io::refresh_redirect_snapshot();
        }

        // 数据面请求：把载荷写进共享内存，socket 上只发一个引用。
        //
        // wire 格式（kSockInvoke 的 body）：i32 functionId, i32 useRegion,
        //   useRegion==1 时 i32 length（载荷在发送方 outbox 里），
        //   否则 byte[] payload（内联）。
        bool invoke_with_region(State &current, int32_t function_id, const uint8_t *data,
                                size_t size, std::vector<uint8_t> *reply)
        {
            wire::Writer request_body;
            std::vector<uint8_t> inline_payload;
            bool used_region = false;

            if (size > kInlineLimit && current.outbox != nullptr)
            {
                std::lock_guard<std::mutex> lock(current.region_mutex);
                used_region = shm::write_record(current.outbox, data, size);
            }
            if (!used_region && data != nullptr && size > 0)
            {
                if (size > kMaxPayload)
                {
                    LOGW("link: payload of %zu bytes exceeds the limit (%zu)", size,
                         kMaxPayload);
                    return false;
                }
                inline_payload.assign(data, data + size);
            }

            request_body.i32(function_id);
            request_body.i32(used_region ? 1 : 0);
            if (used_region)
            {
                request_body.i32(static_cast<int32_t>(size));
            }
            else
            {
                request_body.bytes(inline_payload);
            }

            std::vector<uint8_t> reply_body;
            if (!sock::client_request(kSockInvoke, request_body.data(), &reply_body))
            {
                return false;
            }
            wire::Reader reader(reply_body.data(), reply_body.size());
            int32_t status = kErrRemote;
            if (!reader.i32(&status) || status != kOk)
            {
                return false;
            }
            // 回包同样是「共享内存引用或内联」两种形态。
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
                    std::lock_guard<std::mutex> lock(current.region_mutex);
                    matched = shm::read_record(current.inbox, &payload) &&
                              payload.size() == static_cast<size_t>(length);
                }
                if (!matched)
                {
                    // 共享内存里的记录与声明长度不一致：视为失败，让调用方重试。
                    LOGW("link: the shared region record does not match the declared length");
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
        // socket 回调
        // ------------------------------------------------------------------

        void on_registered(const ClientInfo &info, const RemoteConfig &config,
                           const box::config::LibrarySets &sets)
        {
            // 服务端名单是权威值：先应用它（maps 立刻按它过滤），再应用配置。
            // 一次发布四份表：隐藏 / 自身 / shim / 自有目录。
            if (!sets.empty())
            {
                const size_t applied = set_library_sets(sets);
                state().hidden_count.store(static_cast<int>(applied), std::memory_order_release);
            }
            apply_remote_config(config);
            State &current = state();
            {
                std::lock_guard<std::mutex> lock(current.mutex);
                // service 按 vpid 解析出来的完整身份（vpid / parentVpid / vuid /
                // userId / packageName / processName）。pid 仍以本进程的为准。
                current.info = info;
                current.info.pid = static_cast<int32_t>(getpid());
                if (info.packageName[0] == '\0' && config.packageName[0] != '\0')
                {
                    copy_truncated(current.info.packageName, sizeof(current.info.packageName),
                                   config.packageName);
                }
            }
            LOGI("link: registered as pid=%d (%s, userId=%d, vpid=%d)", current.info.pid,
                 current.info.processName[0] != '\0' ? current.info.processName : "unknown",
                 current.info.userId, current.info.vpid);

            // 把自己的发送区交给服务端：之后服务端调本进程的函数时，大载荷就写进这块
            // 内存而不是塞进 socket 消息里。
            //
            // 放在注册成功之后（服务端要先认识这个 pid 才能挂上映射），但仍然在本线程
            // —— 客户端循环线程，不是 socket 读线程，所以这里发同步请求是安全的
            // （服务端在它自己的读线程里处理，回包由我们的读线程交回）。
            if (current.outbox != nullptr)
            {
                std::vector<uint8_t> reply;
                if (!sock::client_send_fd(kSockAttachRegion, {}, shm::fd_of(current.outbox),
                                          &reply, 800))
                {
                    // 不致命：数据面退回内联，控制面完全不受影响。
                    LOGW("link: unable to hand the shared region to the service; "
                         "large payloads will be sent inline");
                }
            }
        }

        // 处理附带 fd 的消息（kSockAttachRegion）：把对端的发送区映射成我们的 inbox。
        void adopt_region(State &current, int fd)
        {
            if (fd < 0)
            {
                return;
            }
            shm::Region *region = shm::attach(fd); // attach 成功时会 close(fd)
            if (region == nullptr)
            {
                close(fd);
                return;
            }
            shm::Region *previous = nullptr;
            {
                std::lock_guard<std::mutex> lock(current.mutex);
                previous = current.inbox;
                current.inbox = region;
            }
            // 旧映射在锁外销毁：destroy 只做 munmap，但没必要占着锁。
            shm::destroy(previous);
        }

        bool dispatch(int32_t peer_pid, uint32_t code, const uint8_t *body, size_t size, int fd,
                      std::vector<uint8_t> *reply)
        {
            (void) peer_pid;
            wire::Reader reader(body, size);
            wire::Writer writer;
            State &current = state();

            switch (code)
            {
                case kSockAttachRegion:
                {
                    // 对端把自己的发送区交过来，我们只读映射它。
                    adopt_region(current, fd);
                    writer.i32(kOk);
                    *reply = std::move(writer.data());
                    return true;
                }
                case kSockQuit:
                {
                    // 先写好回包再安排退出：schedule_quit 起独立线程延迟 SIGKILL，
                    // 本函数立刻返回让读线程把回包写出去。
                    writer.i32(kOk);
                    *reply = std::move(writer.data());
                    schedule_quit();
                    return true;
                }
                case kSockSetHiddenLibraries:
                {
                    std::vector<std::string> libraries;
                    if (!reader.strings(&libraries))
                    {
                        writer.i32(kErrBadArgument);
                        *reply = std::move(writer.data());
                        return true;
                    }
                    const size_t applied = set_hidden_libraries(libraries);
                    current.hidden_count.store(static_cast<int>(applied),
                                              std::memory_order_release);
                    writer.i32(kOk);
                    writer.i32(static_cast<int32_t>(applied));
                    *reply = std::move(writer.data());
                    return true;
                }
                case kSockSetLibrarySets:
                {
                    box::config::LibrarySets sets;
                    if (!reader.library_sets(&sets))
                    {
                        writer.i32(kErrBadArgument);
                        *reply = std::move(writer.data());
                        return true;
                    }
                    const size_t applied = set_library_sets(sets);
                    current.hidden_count.store(static_cast<int>(applied),
                                              std::memory_order_release);
                    writer.i32(kOk);
                    writer.i32(static_cast<int32_t>(applied));
                    *reply = std::move(writer.data());
                    return true;
                }
                case kSockSetClientConfig:
                {
                    RemoteConfig config{};
                    if (!reader.remote_config(&config))
                    {
                        writer.i32(kErrBadArgument);
                        *reply = std::move(writer.data());
                        return true;
                    }
                    apply_remote_config(config);
                    writer.i32(kOk);
                    *reply = std::move(writer.data());
                    return true;
                }
                case kSockInvoke:
                {
                    int32_t function_id = 0;
                    int32_t use_region = 0;
                    if (!reader.i32(&function_id) || !reader.i32(&use_region))
                    {
                        writer.i32(kErrBadArgument);
                        writer.i32(0);
                        *reply = std::move(writer.data());
                        return true;
                    }
                    std::vector<uint8_t> payload;
                    if (use_region != 0)
                    {
                        int32_t length = 0;
                        if (!reader.i32(&length) || length < 0 ||
                            static_cast<size_t>(length) > kMaxPayload)
                        {
                            writer.i32(kErrBadArgument);
                            writer.i32(0);
                            *reply = std::move(writer.data());
                            return true;
                        }
                        bool matched = false;
                        {
                            std::lock_guard<std::mutex> lock(current.region_mutex);
                            matched = shm::read_record(current.inbox, &payload) &&
                                      payload.size() == static_cast<size_t>(length);
                        }
                        if (!matched)
                        {
                            writer.i32(kErrRemote);
                            writer.i32(0);
                            *reply = std::move(writer.data());
                            return true;
                        }
                    }
                    else if (!reader.bytes(&payload, kMaxPayload))
                    {
                        writer.i32(kErrBadArgument);
                        writer.i32(0);
                        *reply = std::move(writer.data());
                        return true;
                    }

                    std::vector<uint8_t> result;
                    if (!dispatch_handler(function_id, payload.data(), payload.size(), &result))
                    {
                        writer.i32(kErrRemote);
                        writer.i32(0);
                        *reply = std::move(writer.data());
                        return true;
                    }

                    // 回包同样优先走共享内存，超限就退回内联（内联上限即载荷上限）。
                    bool reply_region = false;
                    if (result.size() > kInlineLimit && current.outbox != nullptr)
                    {
                        std::lock_guard<std::mutex> lock(current.region_mutex);
                        reply_region = shm::write_record(current.outbox, result.data(),
                                                         result.size());
                    }
                    if (reply_region)
                    {
                        writer.i32(kOk);
                        writer.i32(1);
                        writer.i32(static_cast<int32_t>(result.size()));
                    }
                    else if (result.size() > kMaxPayload)
                    {
                        LOGW("link: handler %d produced %zu bytes (limit %zu); rejected",
                             function_id, result.size(), kMaxPayload);
                        writer.i32(kErrTooLarge);
                        writer.i32(0);
                    }
                    else
                    {
                        writer.i32(kOk);
                        writer.i32(0);
                        writer.bytes(result);
                    }
                    *reply = std::move(writer.data());
                    return true;
                }
                default:
                    break;
            }
            return false;
        }

    } // namespace

    // 环境变量 / 配置里解析出 vpid。只有 BOX_VPID（或 VMCore.native_setVpid 提前写入的
    // 那个值）算数；解析失败返回 -1。
    static int32_t resolve_vpid()
    {
        const char *value = getenv(box::kVpidEnvName);
        if (value != nullptr && value[0] != '\0')
        {
            char *end = nullptr;
            const long parsed = strtol(value, &end, 10);
            if (end != value && parsed >= 0 && parsed <= 0x7FFFFFFF)
            {
                return static_cast<int32_t>(parsed);
            }
        }
        // ART 进程在 VMCore.native_setVpid 之前还没有 vpid。
        return box::kVpidUnknown;
    }

    namespace
    {
        // 把身份/配置写进本进程状态，并确保发送区存在。两条入口（构造函数与
        // VMCore.native_setVpid）共用。
        //
        // vpid 在这里有两种含义，由 is_child 区分（见 link_protocol.h 的 kSockRegister）：
        //   * is_child == false：这是本进程自己的 vpid，parentVpid 记 -1（虚拟应用主进程）。
        //   * is_child == true ：这是父进程的 vpid，本进程的 vpid 由 service 分配，
        //     要等注册回包才知道。
        void prepare_state(int32_t vpid, bool is_child)
        {
            ClientInfo seed{};
            seed.pid = static_cast<int32_t>(getpid());
            seed.vpid = vpid;
            seed.parentVpid = is_child ? vpid : kRootParentVpid;

            State &current = state();
            std::lock_guard<std::mutex> lock(current.mutex);
            current.info = seed;
            // 数据面：先建好本进程的发送区。建不起来（低版本没有 memfd/ashmem）
            // 就退化成全内联，功能不受影响。
            if (current.outbox == nullptr)
            {
                current.outbox = shm::create();
            }
        }

        // 注册回包里解析出来的本进程 vpid；还没拿到就当 fallback 用。
        // 子孙进程的 vpid 由 service 现分配，和 BOX_VPID 里那个（父进程的）不是一个值。
        int32_t own_vpid_or(int32_t fallback)
        {
            State &current = state();
            std::lock_guard<std::mutex> lock(current.mutex);
            return current.info.vpid >= 0 ? current.info.vpid : fallback;
        }
    } // namespace

    void preload_init()
    {
        const int32_t vpid = resolve_vpid();

        // ART 进程（zygote fork）在 VMCore.native_setVpid 之前没有 vpid：这时只把模块列表
        // 跑起来（hide/io/syscall 先装 hook），link 的传输层等 set_vpid 再启动。
        // 真正的注册与 clientconfig 等待由 set_vpid 负责。
        if (vpid < 0)
        {
            prepare_state(box::kVpidUnknown, /*is_child=*/false);
            return;
        }

        // preload 构造函数能读到 BOX_VPID，说明本进程是被 exec 出来的子孙进程：
        // 那个值是**父进程**的 vpid，我们自己还没有，由 service 分配。
        prepare_state(vpid, /*is_child=*/true);
        ClientInfo seed{};
        seed.pid = static_cast<int32_t>(getpid());
        seed.vpid = vpid;
        seed.parentVpid = vpid;
        if (!sock::client_start(seed, /*report_as_child=*/true, &dispatch, &on_registered))
        {
            LOGW("link: unable to start the socket transport");
            return;
        }

        // 必须组件：拿到 clientconfig 之后才继续 preload（preload.cpp 里 link 排在最前，
        // 这里阻塞返回，hide/io/syscall 才会接着安装）。
        if (sock::client_wait_for_first_config(kBootstrapWaitMs))
        {
            // 自己的 vpid 可能不是 BOX_VPID 里那个（子孙进程由 service 现分配），
            // 所以落给 io 的一定是回包里解析出来的值。
            const int32_t own_vpid = own_vpid_or(vpid);
            box::io::set_vpid(own_vpid);
            LOGI("link: clientconfig received (vpid=%d, parent=%d); continuing preload",
                 own_vpid, vpid);
        }
        else
        {
            // service 还没就绪 / 被拒绝。降级继续，别把进程永久卡在构造函数里；
            // 后台线程会继续重试，配置到了再补上。
            LOGW("link: clientconfig not received within %d ms (vpid=%d); continuing",
                 kBootstrapWaitMs, vpid);
        }
    }

    bool set_vpid(int32_t vpid, bool wait_for_config)
    {
        if (vpid < 0)
        {
            return false;
        }
        // 先落 vpid：即使注册失败，exec 子进程时也能把正确的 BOX_VPID 传下去。
        box::io::set_vpid(vpid);
        // VMCore.native_setVpid 传进来的是**本进程自己**的 vpid（来自 ClientConfig），
        // 所以这里不是子进程上报路径。
        prepare_state(vpid, /*is_child=*/false);

        ClientInfo seed{};
        seed.pid = static_cast<int32_t>(getpid());
        seed.vpid = vpid;
        seed.parentVpid = kRootParentVpid;
        if (!sock::client_start(seed, /*report_as_child=*/false, &dispatch, &on_registered))
        {
            return false;
        }
        if (!wait_for_config)
        {
            return true;
        }
        const bool ready = sock::client_wait_for_first_config(kBootstrapWaitMs);
        if (!ready)
        {
            LOGW("link: clientconfig not received within %d ms (vpid=%d)", kBootstrapWaitMs,
                 vpid);
        }
        return ready;
    }

    bool client_invoke_service(int32_t function_id, const uint8_t *data, size_t size,
                               std::vector<uint8_t> *reply)
    {
        State &current = state();
        if (!sock::client_connected())
        {
            return false;
        }
        return invoke_with_region(current, function_id, data, size, reply);
    }

} // namespace box::link
