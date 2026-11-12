// AF_UNIX / SOCK_SEQPACKET 传输层的实现。协议语义见 link_socket.h。
//
// 线程模型：
//   * 每条连接一个读线程（pthread，detached）。它独占 fd 的读方向，负责收消息、
//     分发、回包，并在断开时唤醒所有等待中的请求方；
//   * 写方向由 conn->write_mutex 串行化；
//   * 同步请求 = 挂一个 Pending 到连接上 → 写请求 → 在 condition_variable 上等；
//     读线程收到匹配 requestId 的回复时填结果并唤醒。
//
// 这样一条连接上可以同时有「别人发来的请求」和「自己发出的请求」，不会互相卡住。

#include "link_socket.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "link_wire.h"
#include "log.h"

namespace box::link::sock
{
    namespace
    {

        // 单条消息的上限。SOCK_SEQPACKET 是「一条消息一个包」，收小缓冲区会把包
        // 截断（MSG_TRUNC），所以读缓冲必须不小于协议允许的最大消息。
        constexpr size_t kMaxMessage = kMaxPayload + 4096;

        // 抽象命名空间地址前缀。抽象地址不落文件系统，进程退出自动消失，不需要
        // 任何清理，也不会被别的应用看见（同 uid 才连得上，由内核强制）。
        constexpr const char *kAddressPrefix = "blackbox.link.";

        constexpr int32_t kHeaderSize = 8; // code + requestId

        // 一个等待中的同步请求。放在请求方栈上，注册进连接后由读线程完成。
        struct Pending
        {
            int32_t id = 0;
            bool done = false;
            bool ok = false;
            std::vector<uint8_t> body;
        };

        struct Connection
        {
            int fd = -1;
            int32_t peer_pid = -1;
            int32_t peer_uid = -1;
            Dispatch dispatch = nullptr;
            // 连接断开时的回调（服务端用它清理注册表）。只在服务端设置。
            PeerGone gone = nullptr;

            std::mutex write_mutex;
            std::mutex mutex; // 保护 closed / pending / next_id
            std::condition_variable cv;
            std::vector<Pending *> pending;
            int32_t next_id = 1;
            bool closed = false;

            // 引用计数：同一个连接同时被「持有它的容器」和「读线程」引用。
            // 少了它就有 UAF —— client_loop 里 close_connection 之后 reset() 会把
            // 对象删掉，而读线程可能正停在 poll(conn->fd) 上，下一次迭代就会
            // 读已释放的内存；服务端 server_peer_gone 摘表时同理。
            std::atomic<int32_t> refs{1};

            ~Connection()
            {
                if (fd >= 0)
                {
                    close(fd);
                    fd = -1;
                }
            }
        };

        void retain_connection(Connection *conn)
        {
            if (conn != nullptr)
            {
                conn->refs.fetch_add(1, std::memory_order_relaxed);
            }
        }

        void release_connection(Connection *conn)
        {
            if (conn != nullptr && conn->refs.fetch_sub(1, std::memory_order_acq_rel) == 1)
            {
                delete conn;
            }
        }

        // 全局容器一律 heap-new 且不析构：本库会被 LD_PRELOAD 进访客进程，静态
        // 析构器在 fork 出来的子进程里重复执行会踩 bionic 的 FORTIFY（见
        // preload.cpp 的同类注释）。

        int64_t now_ms()
        {
            struct timespec ts
            {
            };
            clock_gettime(CLOCK_MONOTONIC, &ts);
            return static_cast<int64_t>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
        }

        // 组装抽象命名空间地址。返回 addrlen；失败返回 0。
        socklen_t make_address(int32_t uid, struct sockaddr_un *addr)
        {
            char name[64];
            const int length = snprintf(name, sizeof(name), "%s%d", kAddressPrefix, uid);
            if (length <= 0 || static_cast<size_t>(length) >= sizeof(name))
            {
                return 0;
            }
            memset(addr, 0, sizeof(*addr));
            addr->sun_family = AF_UNIX;
            // 抽象命名空间：sun_path[0] == '\0'，其后是名字本体（不含结尾 0）。
            addr->sun_path[0] = '\0';
            memcpy(addr->sun_path + 1, name, static_cast<size_t>(length));
            return static_cast<socklen_t>(offsetof(struct sockaddr_un, sun_path) + 1 + length);
        }

        int create_socket(int type)
        {
            // SOCK_CLOEXEC：exec 出来的子孙进程绝不能继承这条连接（否则服务端会
            // 一直认为原进程还活着）。
            int fd = socket(AF_UNIX, type | SOCK_CLOEXEC, 0);
            if (fd < 0)
            {
                return -1;
            }
            // 防止对端不读导致写操作永久阻塞；MSG_NOSIGNAL 防止 SIGPIPE。
            struct timeval timeout
            {
            };
            timeout.tv_sec = 0;
            timeout.tv_usec = 800 * 1000;
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
            return fd;
        }

        // 写一条完整消息。attach_fd >= 0 时用 SCM_RIGHTS 把该 fd 一并交给对端
        // （共享内存数据面用它上报自己的发送区）。
        //
        // SOCK_SEQPACKET 是「一条消息一个包」，sendmsg 要么整条送出要么报错，
        // 不存在短写，所以不需要循环。
        bool write_all(int fd, const uint8_t *data, size_t size, int attach_fd = -1)
        {
            struct iovec iov
            {
            };
            iov.iov_base = const_cast<uint8_t *>(data);
            iov.iov_len = size;

            // 控制缓冲即使不用也要按 CMSG_SPACE 对齐，这是 sendmsg 的要求。
            char control[CMSG_SPACE(sizeof(int))];
            memset(control, 0, sizeof(control));

            struct msghdr message
            {
            };
            message.msg_iov = &iov;
            message.msg_iovlen = 1;
            if (attach_fd >= 0)
            {
                message.msg_control = control;
                message.msg_controllen = sizeof(control);
                struct cmsghdr *cmsg = CMSG_FIRSTHDR(&message);
                cmsg->cmsg_level = SOL_SOCKET;
                cmsg->cmsg_type = SCM_RIGHTS;
                cmsg->cmsg_len = CMSG_LEN(sizeof(int));
                memcpy(CMSG_DATA(cmsg), &attach_fd, sizeof(int));
            }

            while (true)
            {
                const ssize_t result = sendmsg(fd, &message, MSG_NOSIGNAL);
                if (result < 0)
                {
                    if (errno == EINTR)
                    {
                        continue;
                    }
                    return false;
                }
                return static_cast<size_t>(result) == size;
            }
        }

        std::vector<uint8_t> build_message(uint32_t code, int32_t request_id,
                                           const std::vector<uint8_t> &body)
        {
            std::vector<uint8_t> message;
            message.reserve(kHeaderSize + body.size());
            wire::Writer header;
            header.code(code);
            header.i32(request_id);
            message.insert(message.end(), header.data().begin(), header.data().end());
            message.insert(message.end(), body.begin(), body.end());
            return message;
        }

        // 完成一个等待中的请求（读线程调用）。
        void complete_locked(Connection &conn, int32_t request_id, const uint8_t *body, size_t size)
        {
            for (size_t i = 0; i < conn.pending.size(); ++i)
            {
                Pending *pending = conn.pending[i];
                if (pending->id != request_id)
                {
                    continue;
                }
                pending->body.assign(body, body + size);
                pending->ok = true;
                pending->done = true;
                conn.pending.erase(conn.pending.begin() + static_cast<ptrdiff_t>(i));
                conn.cv.notify_all();
                return;
            }
            // 无人认领的回复：广播（单向下发）的应答就是这种情况，直接丢弃。
        }

        void fail_all_locked(Connection &conn)
        {
            for (Pending *pending : conn.pending)
            {
                pending->done = true;
                pending->ok = false;
            }
            conn.pending.clear();
            conn.cv.notify_all();
        }

        void close_connection(Connection &conn);

        // 读线程主体：收消息 → 回复 / 分发。
        void *read_loop(void *argument)
        {
            auto *conn = static_cast<Connection *>(argument);
            std::vector<uint8_t> buffer(kMaxMessage);

            while (true)
            {
                {
                    std::lock_guard<std::mutex> lock(conn->mutex);
                    if (conn->closed)
                    {
                        break;
                    }
                }

                struct pollfd pfd
                {
                };
                pfd.fd = conn->fd;
                pfd.events = POLLIN;
                const int ready = poll(&pfd, 1, 500);
                if (ready < 0)
                {
                    if (errno == EINTR)
                    {
                        continue;
                    }
                    break;
                }
                if (ready == 0)
                {
                    continue;
                }

                struct iovec iov
                {
                };
                iov.iov_base = buffer.data();
                iov.iov_len = buffer.size();
                // 控制缓冲用来接收 SCM_RIGHTS 附带的 fd（共享内存数据面）。
                // 对齐必须用 CMSG_SPACE，不能直接用 sizeof。
                char control[CMSG_SPACE(sizeof(int))];
                memset(control, 0, sizeof(control));
                struct msghdr message
                {
                };
                message.msg_iov = &iov;
                message.msg_iovlen = 1;
                message.msg_control = control;
                message.msg_controllen = sizeof(control);

                const ssize_t size = recvmsg(conn->fd, &message, 0);
                if (size < 0)
                {
                    if (errno == EINTR)
                    {
                        continue;
                    }
                    break;
                }
                if (size == 0)
                {
                    break; // 对端关闭
                }
                if ((message.msg_flags & MSG_TRUNC) != 0)
                {
                    LOGW("link-sock: dropped a truncated message (%zd bytes) from pid %d", size,
                         conn->peer_pid);
                    continue;
                }
                if (static_cast<size_t>(size) < static_cast<size_t>(kHeaderSize))
                {
                    continue;
                }

                wire::Reader reader(buffer.data(), static_cast<size_t>(size));
                uint32_t code = 0;
                int32_t request_id = 0;
                if (!reader.code(&code) || !reader.i32(&request_id))
                {
                    continue;
                }

                // 取出 SCM_RIGHTS 附带的 fd（没有则为 -1）。所有权在这里转交给
                // 后续逻辑：回复消息不会带 fd，收到就直接关掉。
                int attached_fd = -1;
                for (struct cmsghdr *cmsg = CMSG_FIRSTHDR(&message); cmsg != nullptr;
                     cmsg = CMSG_NXTHDR(&message, cmsg))
                {
                    if (cmsg->cmsg_level != SOL_SOCKET || cmsg->cmsg_type != SCM_RIGHTS)
                    {
                        continue;
                    }
                    if (cmsg->cmsg_len < CMSG_LEN(sizeof(int)))
                    {
                        continue;
                    }
                    int received = -1;
                    memcpy(&received, CMSG_DATA(cmsg), sizeof(int));
                    if (received >= 0)
                    {
                        // exec 出去的子孙不该继承这些 fd（共享内存映射本身已经
                        // 绑在当前进程的地址空间里）。
                        fcntl(received, F_SETFD, FD_CLOEXEC);
                        attached_fd = received;
                    }
                    break;
                }

                if (code == kReplyCode)
                {
                    if (attached_fd >= 0)
                    {
                        close(attached_fd);
                    }
                    std::lock_guard<std::mutex> lock(conn->mutex);
                    complete_locked(*conn, request_id,
                                    buffer.data() + kHeaderSize,
                                    static_cast<size_t>(size) - static_cast<size_t>(kHeaderSize));
                    continue;
                }

                // 对端发来的请求。dispatch 在读线程里执行：实现必须快、不可阻塞
                // （要阻塞的事情自己丢到别的线程，例如自杀请求）。
                std::vector<uint8_t> reply;
                Dispatch handler = conn->dispatch;
                const bool handled =
                        handler != nullptr &&
                        handler(conn->peer_pid, code, buffer.data() + kHeaderSize,
                                static_cast<size_t>(size) - static_cast<size_t>(kHeaderSize),
                                attached_fd, &reply);
                if (!handled)
                {
                    // 回调没接管 fd（返回 false 或者压根没有回调）时由本层关闭。
                    if (attached_fd >= 0)
                    {
                        close(attached_fd);
                    }
                    wire::Writer error;
                    error.i32(kErrRemote);
                    reply = error.data();
                }

                {
                    std::lock_guard<std::mutex> lock(conn->write_mutex);
                    if (conn->closed)
                    {
                        break;
                    }
                    const std::vector<uint8_t> out = build_message(kReplyCode, request_id, reply);
                    if (!write_all(conn->fd, out.data(), out.size()))
                    {
                        break;
                    }
                }
            }

            close_connection(*conn);
            // 读线程持有的那份引用在这里归还（start_reader 里 retain 的那次）。
            release_connection(conn);
            return nullptr;
        }

        void close_connection(Connection &conn)
        {
            {
                std::lock_guard<std::mutex> lock(conn.mutex);
                if (conn.closed)
                {
                    return;
                }
                conn.closed = true;
                fail_all_locked(conn);
            }
            if (conn.fd >= 0)
            {
                close(conn.fd);
                conn.fd = -1;
            }
            // 回调在锁外执行：服务端的清理逻辑要拿注册表的锁。
            PeerGone gone = conn.gone;
            if (gone != nullptr)
            {
                gone(conn.peer_pid);
            }
        }

        bool start_reader(Connection *conn)
        {
            pthread_t thread;
            pthread_attr_t attr;
            pthread_attr_init(&attr);
            // 读线程可能要在进程退出时被直接带走，detach 比 join 简单。
            pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
            // 收消息要等对端写，不需要大栈；访客进程的栈很金贵。
            pthread_attr_setstacksize(&attr, 128 * 1024);
            // 读线程自己持一份引用，读到结束才 release —— 否则持有方先析构连接
            // 就会让读线程踩空。
            retain_connection(conn);
            const int result = pthread_create(&thread, &attr, &read_loop, conn);
            pthread_attr_destroy(&attr);
            if (result != 0)
            {
                release_connection(conn);
                LOGW("link-sock: unable to create the reader thread (%d)", result);
                return false;
            }
            return true;
        }

        bool request(Connection &conn, uint32_t code,
                     const std::vector<uint8_t> &body, std::vector<uint8_t> *reply,
                     int timeout_ms, int attach_fd = -1)
        {
            Pending pending;
            {
                std::lock_guard<std::mutex> lock(conn.mutex);
                if (conn.closed)
                {
                    return false;
                }
                pending.id = conn.next_id++;
                if (conn.next_id <= 0)
                {
                    conn.next_id = 1; // 溢出后回绕，reuse 的 id 不会与在途冲突
                }
                conn.pending.push_back(&pending);
            }

            const std::vector<uint8_t> message = build_message(code, pending.id, body);
            bool sent = false;
            {
                std::lock_guard<std::mutex> lock(conn.write_mutex);
                if (!conn.closed)
                {
                    sent = write_all(conn.fd, message.data(), message.size(), attach_fd);
                }
            }
            if (!sent)
            {
                std::lock_guard<std::mutex> lock(conn.mutex);
                conn.pending.erase(std::remove(conn.pending.begin(), conn.pending.end(), &pending),
                                   conn.pending.end());
                return false;
            }

            std::unique_lock<std::mutex> lock(conn.mutex);
            const int64_t deadline = now_ms() + (timeout_ms > 0 ? timeout_ms : 800);
            while (!pending.done)
            {
                const int64_t remaining = deadline - now_ms();
                if (remaining <= 0)
                {
                    conn.pending.erase(std::remove(conn.pending.begin(), conn.pending.end(),
                                                   &pending),
                                       conn.pending.end());
                    LOGW("link-sock: request %u to pid %d timed out", code, conn.peer_pid);
                    return false;
                }
                conn.cv.wait_for(lock, std::chrono::milliseconds(remaining));
            }

            if (!pending.ok)
            {
                return false;
            }
            if (reply != nullptr)
            {
                *reply = std::move(pending.body);
            }
            return true;
        }

        // ------------------------------------------------------------------
        // 客户端
        // ------------------------------------------------------------------

        struct ClientState
        {
            std::mutex mutex;
            std::condition_variable cv;
            Connection *connection = nullptr;

            // 本进程的身份。seed.vpid 是注册时唯一要上报的东西；其余字段由 service
            // 按 vpid 下发后回填（见 on_registered）。每次再调 client_start 都会用新
            // 种子合并进来，并以新 vpid 重新注册。
            ClientInfo seed;

            // 注册时上报的 vpid 是「父进程的 vpid」还是「本进程自己的 vpid」。
            // 见 link_protocol.h 的 kSockRegister：isChild == 1 时 service 会为这个
            // 进程新分配一个 vpid 并登记子孙记录，回包里的 vpid 才是它自己的。
            bool report_as_child = false;

            Dispatch dispatch = nullptr;
            Registered on_registered = nullptr;
            bool running = false;
            bool connected = false;
            // 首次 clientconfig 已下发（on_registered 执行完毕）。preload 的 link 模块
            // 靠它阻塞等待，见 client_wait_for_first_config()。
            bool first_config_ready = false;
            // 身份被补全后置位：连接线程看到它就用新身份重新注册一次。
            bool renegotiate = false;
            bool thread_started = false;
            pthread_t thread{};
            // 由 atfork 的 child handler 置位：fork 出来的子进程先用一小段时间
            // 让「fork + exec」的常规路径走完 —— 那种子进程马上就要被 exec 覆盖，
            // 先连一次服务端再断开会留下一条没意义的注册/注销记录。
            bool forked = false;
        };

        // 用原子指针而不是函数内 static：fork 出来的子进程会继承一个「线程已经
        // 不存在、但 thread_started 仍为 true」的状态（fork 只复制调用线程），
        // 必须能在子进程里整体换掉这个对象。见下面的 reset_client_state_after_fork()。
        std::atomic<ClientState *> &client_state_slot()
        {
            static std::atomic<ClientState *> *slot = new std::atomic<ClientState *>(nullptr);
            return *slot;
        }

        // 当前 ClientState 属于哪个 pid。fork 之后子进程拿到的是一份「线程已经
        // 不存在、但 thread_started 仍是 true」的副本，必须整体换掉。
        std::atomic<int32_t> &client_state_pid()
        {
            static std::atomic<int32_t> *pid = new std::atomic<int32_t>(0);
            return *pid;
        }

        bool start_client_thread(ClientState &state);

        // fork 之后第一次访问时调用：换一份干净的 ClientState 并（如果父进程
        // 本来就在跑）重新起一个连接线程。
        //
        // 这里绝不能去 lock 旧状态的互斥锁 —— fork 只复制调用线程，旧锁可能正是
        // 被那个已经消失的线程持有的，一 lock 就永久卡死。
        void reset_client_state_after_fork(int32_t pid)
        {
            static std::atomic<int32_t> *done = new std::atomic<int32_t>(0);
            int32_t previous = done->load(std::memory_order_acquire);
            if (previous == pid)
            {
                return;
            }
            if (!done->compare_exchange_strong(previous, pid, std::memory_order_acq_rel))
            {
                // 别的线程正在做同一件事，等它完成。
                while (done->load(std::memory_order_acquire) != pid)
                {
                    sched_yield();
                }
                return;
            }

            auto *fresh = new ClientState();
            ClientState *old = client_state_slot().load(std::memory_order_acquire);
            if (old != nullptr)
            {
                // 只做无锁的字段拷贝：这些都是 fork 之前写好的普通值。
                fresh->seed = old->seed;
                // 父进程的身份里带着父进程的 pid；子进程必须换成自己的，否则
                // 服务端会把它当成父进程的重复注册。
                fresh->seed.pid = pid;
                // fork 出来的子进程没有自己的 vpid：它继承来的那个是**父进程**的，
                // 必须让 service 为它新分配一个（见 link_protocol.h 的 isChild）。
                fresh->report_as_child = true;
                fresh->dispatch = old->dispatch;
                fresh->on_registered = old->on_registered;
                fresh->running = old->running;
                // 子进程要自己重连、等新的一次注册回包，不能沿用父进程的"已就绪"。
                fresh->first_config_ready = false;
                Connection *inherited = old->connection;
                if (inherited != nullptr && inherited->fd >= 0)
                {
                    // 继承来的 fd 还连着服务端，而服务端把这条连接记在父进程的
                    // pid 上。子进程必须自己重连，先把这个 fd 关掉（对象本身是
                    // 父进程的，这里只关 fd，不 release 引用）。
                    close(inherited->fd);
                    inherited->fd = -1;
                }
            }
            client_state_slot().store(fresh, std::memory_order_release);
            client_state_pid().store(pid, std::memory_order_release);

            if (fresh->running)
            {
                start_client_thread(*fresh);
            }
        }

        ClientState &client_state()
        {
            const int32_t pid = static_cast<int32_t>(getpid());
            if (client_state_pid().load(std::memory_order_acquire) != pid)
            {
                reset_client_state_after_fork(pid);
            }
            std::atomic<ClientState *> &slot = client_state_slot();
            ClientState *state = slot.load(std::memory_order_acquire);
            if (state == nullptr)
            {
                ClientState *fresh = new ClientState();
                ClientState *expected = nullptr;
                if (!slot.compare_exchange_strong(expected, fresh, std::memory_order_acq_rel))
                {
                    delete fresh;
                    state = slot.load(std::memory_order_acquire);
                }
                else
                {
                    state = fresh;
                }
            }
            return *state;
        }

        // 建立一条连接（阻塞，带超时）。成功返回已连上的 Connection（refs=1，
        // 调用方拥有这一份引用）。
        Connection *client_connect(int32_t uid, int timeout_ms)
        {
            struct sockaddr_un address
            {
            };
            const socklen_t address_length = make_address(uid, &address);
            if (address_length == 0)
            {
                return nullptr;
            }

            const int fd = create_socket(SOCK_SEQPACKET);
            if (fd < 0)
            {
                return nullptr;
            }

            // 非阻塞 connect + poll，才能在服务端不存在时快速失败而不是等几十秒。
            const int flags = fcntl(fd, F_GETFL, 0);
            fcntl(fd, F_SETFL, flags | O_NONBLOCK);
            int result = connect(fd, reinterpret_cast<struct sockaddr *>(&address), address_length);
            if (result < 0 && errno == EINPROGRESS)
            {
                struct pollfd pfd
                {
                };
                pfd.fd = fd;
                pfd.events = POLLOUT;
                const int ready = poll(&pfd, 1, timeout_ms);
                if (ready <= 0)
                {
                    close(fd);
                    return nullptr;
                }
                int error = 0;
                socklen_t length = sizeof(error);
                if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) != 0 || error != 0)
                {
                    close(fd);
                    return nullptr;
                }
            }
            else if (result < 0)
            {
                close(fd);
                return nullptr;
            }
            fcntl(fd, F_SETFL, flags);

            auto *conn = new Connection();
            conn->fd = fd;
            conn->peer_pid = getpid(); // 服务端视角的对端就是本进程，这里只做日志用
            return conn;
        }

        // 注册结果：除了成功/失败，还要区分「这个进程不属于任何虚拟应用」——
        // 那种情况下重试永远不会成功，客户端应该直接停掉后台线程。
        enum class RegisterResult
        {
            kOk,
            kRejected,   // 服务端拒绝（非本应用的进程）：不再重试
            kFailed,     // 网络/协议层失败：可以重连重试
        };

        // 连接后立刻注册，顺便把 service 按 vpid 发放的 clientconfig 拿回来。
        //
        // 只上报 (vpid, isChild)：service 用它查出 ProcessRecord，回包带上完整身份
        // （ClientInfo）与运行期配置（RemoteConfig）。isChild == 1 表示上报的是**父**
        // 进程的 vpid，service 会为本进程分配一个新的 vpid 并在回包里带回来。
        // 两个字段都无效的进程（宿主辅助进程）会被拒绝。
        RegisterResult client_register(Connection &conn, const ClientInfo &seed, bool report_as_child,
                                       ClientInfo *identity, RemoteConfig *config,
                                       box::config::LibrarySets *sets)
        {
            wire::Writer writer;
            writer.i32(kProtocolVersion);
            writer.i32(seed.vpid);
            writer.i32(report_as_child ? 1 : 0);

            std::vector<uint8_t> reply;
            if (!request(conn, kSockRegister, writer.data(), &reply, 800))
            {
                return RegisterResult::kFailed;
            }
            wire::Reader reader(reply.data(), reply.size());
            int32_t result = kErrRemote;
            if (!reader.i32(&result))
            {
                return RegisterResult::kFailed;
            }
            if (result == kErrPermission)
            {
                // service 认不出这个 vpid 属于哪个虚拟应用。可能是普通系统进程，也
                // 可能是 service 的解析器还没装好 —— 由调用方决定是放弃还是放慢重试。
                return RegisterResult::kRejected;
            }
            if (result != kOk)
            {
                LOGW("link-sock: registration rejected (result=%d)", result);
                return RegisterResult::kFailed;
            }

            // 回包：ClientInfo（解析好的身份）+ hasSets + RemoteConfig（clientconfig）
            // + [框架名单四份表]。服务端在注册回包里一次给全，省掉额外的拉取往返。
            ClientInfo loaded_info{};
            int32_t has_sets = 0;
            RemoteConfig loaded_config{};
            if (!reader.client_info(&loaded_info) || !reader.i32(&has_sets) ||
                !reader.remote_config(&loaded_config))
            {
                return RegisterResult::kFailed;
            }
            box::config::LibrarySets loaded_sets;
            if (has_sets != 0 && !reader.library_sets(&loaded_sets))
            {
                return RegisterResult::kFailed;
            }
            if (sets != nullptr)
            {
                *sets = loaded_sets;
            }
            if (identity != nullptr)
            {
                *identity = loaded_info;
            }
            if (config != nullptr)
            {
                *config = loaded_config;
            }
            return RegisterResult::kOk;
        }

        // 客户端后台线程：连不上就退避重试，连上之后守着同一条连接直到断开。
        void *client_loop(void *argument)
        {
            auto *state = static_cast<ClientState *>(argument);
            int backoff_ms = 200;

            {
                std::lock_guard<std::mutex> lock(state->mutex);
                if (state->forked)
                {
                    state->forked = false;
                    // fork + exec 是绝对主流：子进程通常在微秒级就 exec 掉了。
                    // 先等一下，免得给一个马上要消失的 pid 注册再注销。
                    usleep(150 * 1000);
                }
            }

            while (true)
            {
                {
                    std::lock_guard<std::mutex> lock(state->mutex);
                    if (!state->running)
                    {
                        break;
                    }
                }

                const int32_t uid = getuid();
                Connection *conn = client_connect(uid, 300);
                if (conn == nullptr)
                {
                    // 服务端还没起来（或者这不是虚拟进程）：退避后重试。
                    for (int slept = 0; slept < backoff_ms; slept += 50)
                    {
                        {
                            std::lock_guard<std::mutex> lock(state->mutex);
                            if (!state->running)
                            {
                                return nullptr;
                            }
                        }
                        usleep(50 * 1000);
                    }
                    backoff_ms = std::min(backoff_ms * 2, 5000);
                    continue;
                }

                // 注意这里**不**重置 backoff_ms：注册失败会走下面的退避分支，如果每次
                // 重连都把它打回 200ms，退避就退化了（等价于固定 200ms 忙轮询）。
                // 真正的重置放在注册成功之后。
                {
                    std::lock_guard<std::mutex> lock(state->mutex);
                    conn->dispatch = state->dispatch;
                }

                ClientInfo seed;
                bool report_as_child = false;
                {
                    std::lock_guard<std::mutex> lock(state->mutex);
                    seed = state->seed;
                    report_as_child = state->report_as_child;
                }

                // 读线程必须在注册**之前**起来：client_register 是一次同步请求，
                // 回包要由读线程交给 request() 的 Pending 才会返回。曾经把
                // start_reader 放在注册成功之后，结果注册回包永远没人读，
                // 每次都在 800ms 后超时，然后重连、再超时，无限循环。
                if (!start_reader(conn))
                {
                    close_connection(*conn);
                    release_connection(conn);
                    continue;
                }

                ClientInfo identity{};
                RemoteConfig config{};
                box::config::LibrarySets sets;
                const RegisterResult registered =
                        client_register(*conn, seed, report_as_child, &identity, &config, &sets);
                if (registered != RegisterResult::kOk)
                {
                    // 被拒或网络/协议失败：一律放慢重试，不永久放弃。
                    //
                    // link 现在是必须组件，而引导面只有一个 vpid —— 带 BOX_VPID 的进程
                    // 一定是虚拟进程，被拒基本只可能是时序问题（:black 的 Java 解析器
                    // 还没装好 / ProcessRecord 尚未登记 / service 正在重启）。永久放弃
                    // 会让这个进程再也拿不到 clientconfig。preload 侧另有
                    // client_wait_for_first_config 的超时兜底，后台线程可以在那之后
                    // 继续重试、等 service 就绪再补上配置。
                    close_connection(*conn);
                    release_connection(conn);
                    // 退避从短到长：被拒往往是「:black 那边 ProcessRecord 还没登记」这种
                    // 毫秒级窗口，固定等 2s 会让冷启动的第一个 clientconfig 白等好几秒
                    // （preload 侧只阻塞 3000ms，一次 2s 的退避就吃掉大半预算，日志里
                    // "clientconfig not received within 3000 ms" 就是这么来的）。
                    // 上限保持 2s，长期失败时不会变成忙轮询。
                    usleep(backoff_ms * 1000);
                    backoff_ms = std::min(backoff_ms * 2, 2000);
                    continue;
                }
                // 注册成功：退避归零，下一次失败重新从 200ms 起步。
                backoff_ms = 200;

                {
                    // 所有权移交给 state，之后由 state->connection 负责 release。
                    std::lock_guard<std::mutex> lock(state->mutex);
                    state->connected = true;
                    state->connection = conn;
                    // 回包里的 vpid 已经是本进程自己的了（子孙进程的 vpid 由 service
                    // 在这一轮注册里新分配），之后的重连都按「自己的 vpid」上报。
                    state->report_as_child = false;
                    state->seed.vpid = identity.vpid;
                    state->seed.parentVpid = identity.parentVpid;
                }
                conn = nullptr;
                state->cv.notify_all();

                Registered on_registered = state->on_registered;
                if (on_registered != nullptr)
                {
                    // 回调在后台线程执行：实现只做发布式写入（换快照指针），不阻塞。
                    on_registered(identity, config, sets);
                }
                {
                    // 配置已经应用完，叫醒在 preload 里阻塞等待 clientconfig 的线程。
                    std::lock_guard<std::mutex> lock(state->mutex);
                    state->first_config_ready = true;
                }
                state->cv.notify_all();

                // 守着这条连接直到读线程把它标记为 closed（或者身份被补全）。
                while (true)
                {
                    usleep(100 * 1000);
                    std::lock_guard<std::mutex> lock(state->mutex);
                    if (!state->running)
                    {
                        if (state->connection != nullptr)
                        {
                            close_connection(*state->connection);
                            release_connection(state->connection);
                            state->connection = nullptr;
                        }
                        state->connected = false;
                        return nullptr;
                    }
                    if (state->renegotiate)
                    {
                        // 身份补全了：断开这条"匿名"连接，用新身份重新注册。
                        state->renegotiate = false;
                        if (state->connection != nullptr)
                        {
                            close_connection(*state->connection);
                            release_connection(state->connection);
                            state->connection = nullptr;
                        }
                        break;
                    }
                    if (state->connection == nullptr || state->connection->closed)
                    {
                        break;
                    }
                }

                {
                    std::lock_guard<std::mutex> lock(state->mutex);
                    state->connected = false;
                    if (state->connection != nullptr)
                    {
                        // 读线程可能已经自己关了（closed），close_connection 幂等。
                        close_connection(*state->connection);
                        release_connection(state->connection);
                        state->connection = nullptr;
                    }
                }
                // 断开后重连：服务端可能重启了。
                usleep(200 * 1000);
            }

            std::lock_guard<std::mutex> lock(state->mutex);
            state->connected = false;
            if (state->connection != nullptr)
            {
                close_connection(*state->connection);
                release_connection(state->connection);
                state->connection = nullptr;
            }
            return nullptr;
        }

        // ------------------------------------------------------------------
        // 服务端
        // ------------------------------------------------------------------

        struct Peer
        {
            Connection *connection = nullptr;
        };

        struct ServerState
        {
            std::mutex mutex;
            int listen_fd = -1;
            int32_t uid = -1;
            Dispatch dispatch = nullptr;
            PeerGone gone = nullptr;
            bool running = false;
            bool thread_started = false;
            pthread_t thread{};
            std::vector<std::unique_ptr<Peer>> peers;
        };

        ServerState &server_state()
        {
            static ServerState *state = new ServerState();
            return *state;
        }

        bool peer_credentials(int fd, int32_t *pid, int32_t *uid)
        {
            struct ucred credentials
            {
            };
            socklen_t length = sizeof(credentials);
            if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &credentials, &length) != 0)
            {
                return false;
            }
            if (pid != nullptr)
            {
                *pid = credentials.pid;
            }
            if (uid != nullptr)
            {
                *uid = static_cast<int32_t>(credentials.uid);
            }
            return true;
        }

        // 断开时把 Peer 从表里摘掉并回调。
        void server_peer_gone(int32_t pid)
        {
            ServerState &state = server_state();
            PeerGone gone = nullptr;
            {
                std::lock_guard<std::mutex> lock(state.mutex);
                auto &peers = state.peers;
                for (auto it = peers.begin(); it != peers.end(); ++it)
                {
                    if ((*it)->connection != nullptr && (*it)->connection->peer_pid == pid)
                    {
                        // 容器持有的那份引用在这里归还；读线程另有自己的一份。
                        Connection *connection = (*it)->connection;
                        (*it)->connection = nullptr;
                        peers.erase(it);
                        release_connection(connection);
                        break;
                    }
                }
                gone = state.gone;
            }
            if (gone != nullptr)
            {
                gone(pid);
            }
        }

        void *accept_loop(void *argument)
        {
            auto *state = static_cast<ServerState *>(argument);
            while (true)
            {
                int listen_fd = -1;
                {
                    std::lock_guard<std::mutex> lock(state->mutex);
                    if (!state->running)
                    {
                        break;
                    }
                    listen_fd = state->listen_fd;
                }
                if (listen_fd < 0)
                {
                    break;
                }

                struct pollfd pfd
                {
                };
                pfd.fd = listen_fd;
                pfd.events = POLLIN;
                const int ready = poll(&pfd, 1, 500);
                if (ready < 0)
                {
                    if (errno == EINTR)
                    {
                        continue;
                    }
                    break;
                }
                if (ready == 0)
                {
                    continue;
                }

                const int fd = accept4(listen_fd, nullptr, nullptr, SOCK_CLOEXEC);
                if (fd < 0)
                {
                    if (errno == EINTR || errno == EAGAIN)
                    {
                        continue;
                    }
                    break;
                }

                struct timeval timeout
                {
                };
                timeout.tv_sec = 0;
                timeout.tv_usec = 800 * 1000;
                setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));

                int32_t peer_pid = -1;
                int32_t peer_uid = -1;
                if (!peer_credentials(fd, &peer_pid, &peer_uid))
                {
                    close(fd);
                    continue;
                }
                if (peer_uid != state->uid)
                {
                    // 同 uid 是内核强制的；这里再挡一次，防止将来监听地址被人猜中。
                    LOGW("link-sock: rejected a connection from uid %d", peer_uid);
                    close(fd);
                    continue;
                }

                auto peer = std::make_unique<Peer>();
                peer->connection = new Connection();
                peer->connection->fd = fd;
                peer->connection->peer_pid = peer_pid;
                peer->connection->peer_uid = peer_uid;
                peer->connection->dispatch = state->dispatch;
                peer->connection->gone = &server_peer_gone;

                Connection *connection = peer->connection;
                {
                    std::lock_guard<std::mutex> lock(state->mutex);
                    state->peers.push_back(std::move(peer));
                }
                if (!start_reader(connection))
                {
                    // close_connection 会回调 server_peer_gone，而后者会摘表并归还
                    // 容器那一份引用 —— 有可能正好把对象删掉。这里先借一份临时
                    // 引用，保证调用期间对象还活着。
                    retain_connection(connection);
                    close_connection(*connection);
                    release_connection(connection);
                }
            }
            return nullptr;
        }

        bool start_client_thread(ClientState &state)
        {
            std::lock_guard<std::mutex> lock(state.mutex);
            if (state.thread_started)
            {
                return true;
            }
            pthread_attr_t attr;
            pthread_attr_init(&attr);
            pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
            pthread_attr_setstacksize(&attr, 256 * 1024);
            const int result = pthread_create(&state.thread, &attr, &client_loop, &state);
            pthread_attr_destroy(&attr);
            if (result != 0)
            {
                LOGW("link-sock: unable to create the client thread (%d)", result);
                state.running = false;
                return false;
            }
            state.thread_started = true;
            return true;
        }

        // 返回的引用是**加过的**：调用方用完必须 release_connection。否则从
        // 「查表」到「发请求」这段时间里对端断开、表被摘掉，指针就悬空了。
        Connection *find_connection(int32_t pid)
        {
            ServerState &state = server_state();
            std::lock_guard<std::mutex> lock(state.mutex);
            for (auto &peer : state.peers)
            {
                if (peer->connection != nullptr && peer->connection->peer_pid == pid &&
                    !peer->connection->closed)
                {
                    retain_connection(peer->connection);
                    return peer->connection;
                }
            }
            return nullptr;
        }

    } // namespace

    // ----------------------------------------------------------------------
    // 客户端公开接口
    // ----------------------------------------------------------------------

    namespace
    {

        // 字段级合并：新值"有效"才覆盖旧值。身份信息是分几次告知的（preload 阶段
        // 只知道 pid，Java 起来之后才知道 vpid），直接赋值会把先前填好的字段冲成空。
        void merge_identity(ClientInfo &destination, const ClientInfo &source)
        {
            if (source.pid > 0)
            {
                destination.pid = source.pid;
            }
            // vpid 允许是 0（第一个虚拟进程槽位），只有 -1（未知）才不覆盖。
            if (source.vpid >= 0)
            {
                destination.vpid = source.vpid;
            }
            // parentVpid 同理：-1 是「虚拟应用主进程」这个有意义的取值，所以只在
            // 来源明确给出一个非 -1 的父 vpid 时才覆盖。
            if (source.parentVpid >= 0)
            {
                destination.parentVpid = source.parentVpid;
            }
            if (source.vuid > 0)
            {
                destination.vuid = source.vuid;
            }
            if (source.userId != 0)
            {
                destination.userId = source.userId;
            }
            if (source.packageName[0] != '\0')
            {
                copy_truncated(destination.packageName, sizeof(destination.packageName),
                               source.packageName);
            }
            if (source.processName[0] != '\0')
            {
                copy_truncated(destination.processName, sizeof(destination.processName),
                               source.processName);
            }
        }

    } // namespace

    namespace
    {
        // fork 之后在子进程里重建客户端状态并重新起连接线程。
        //
        // 为什么需要它：fork 只复制调用线程，后台连接线程在子进程里根本不存在；
        // 而 ClientState 里的 thread_started 会原样继承成 true，于是子进程再调
        // client_start 会直接 return —— 那个进程永远注册不上（真机上表现为
        // `com.xxx:main` fork 出的同命令行子进程不出现在已注册进程列表里）。
        //
        // 必须用 pthread_atfork 而不是靠「下次调用时惰性重置」：fork 出的子进程
        // 可能再也不碰 link 的任何接口，惰性重置永远等不到触发点。
        //
        // 这里不能碰旧锁（旧锁可能被已经消失的线程持有），所以只做 lock-free 的
        // 字段拷贝 + 换对象 + 起新线程。
        void on_fork_child()
        {
            const int32_t pid = static_cast<int32_t>(getpid());
            ClientState *old = client_state_slot().load(std::memory_order_acquire);
            if (old == nullptr)
            {
                return;
            }
            auto *fresh = new ClientState();
            fresh->seed = old->seed;
            fresh->seed.pid = pid;
            fresh->dispatch = old->dispatch;
            fresh->on_registered = old->on_registered;
            fresh->running = old->running;
            fresh->forked = true;
            // 子进程要自己重连、等新的一次注册回包，不能沿用父进程的"已就绪"。
            fresh->first_config_ready = false;
            Connection *inherited = old->connection;
            if (inherited != nullptr && inherited->fd >= 0)
            {
                // 这条连接在服务端绑的是父进程的 pid，子进程必须自己重连。
                close(inherited->fd);
                inherited->fd = -1;
            }
            client_state_slot().store(fresh, std::memory_order_release);
            client_state_pid().store(pid, std::memory_order_release);
            if (fresh->running)
            {
                start_client_thread(*fresh);
            }
        }

        void ensure_atfork_registered()
        {
            static std::atomic<bool> *registered = new std::atomic<bool>(false);
            bool expected = false;
            if (!registered->compare_exchange_strong(expected, true, std::memory_order_acq_rel))
            {
                return;
            }
            // 只有 prepare/parent 为空、child 非空：不需要协调任何锁（我们本来
            // 就不锁旧状态）。
            pthread_atfork(nullptr, nullptr, &on_fork_child);
        }

    } // namespace

    bool client_start(const ClientInfo &seed, bool report_as_child, Dispatch dispatch,
                      Registered on_registered)
    {
        ensure_atfork_registered();
        // client_state() 会先检查 pid：fork 出来的子进程在这里换成一份干净状态，
        // 并把父进程的连接线程重新起起来（否则子进程永远注册不上）。
        ClientState &state = client_state();
        {
            std::lock_guard<std::mutex> lock(state.mutex);
            const int32_t previous_vpid = state.seed.vpid;
            merge_identity(state.seed, seed);
            // vpid 变了（例如 ART 进程在 VMCore.native_setVpid 之前是 -1，之后是真实槽位）：
            // 旧配置可能属于另一个虚拟应用，必须等按新 vpid 重新注册后才算就绪。
            if (state.seed.vpid != previous_vpid)
            {
                state.first_config_ready = false;
            }
            state.dispatch = dispatch;
            state.on_registered = on_registered;
            state.report_as_child = report_as_child;
            state.running = true;
            if (state.thread_started)
            {
                // 已经在跑：种子信息可能变了（例如 Java 侧刚补上了 vpid），
                // 让后台线程用新身份重新注册一次。
                if (state.connected)
                {
                    state.renegotiate = true;
                    state.cv.notify_all();
                }
                return true;
            }
        }

        return start_client_thread(state);
    }

    bool client_connected()
    {
        ClientState &state = client_state();
        std::lock_guard<std::mutex> lock(state.mutex);
        return state.connected && state.connection != nullptr && !state.connection->closed;
    }

    bool client_wait_for_first_config(int timeout_ms)
    {
        ClientState &state = client_state();
        std::unique_lock<std::mutex> lock(state.mutex);
        if (state.first_config_ready)
        {
            return true;
        }
        if (timeout_ms <= 0)
        {
            return false;
        }
        return state.cv.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                                 [&state] { return state.first_config_ready; });
    }

    namespace
    {
        // 取当前连接的临时引用。调用方用完必须 release_connection：否则从
        // 「取连接」到「发请求」这段窗口里连接被关闭，指针就悬空了。
        Connection *current_connection()
        {
            ClientState &state = client_state();
            std::lock_guard<std::mutex> lock(state.mutex);
            if (state.connection == nullptr || state.connection->closed)
            {
                return nullptr;
            }
            retain_connection(state.connection);
            return state.connection;
        }
    } // namespace

    bool client_request(uint32_t code, const std::vector<uint8_t> &body,
                        std::vector<uint8_t> *reply, int timeout_ms)
    {
        Connection *connection = current_connection();
        if (connection == nullptr)
        {
            return false;
        }
        const bool result = request(*connection, code, body, reply, timeout_ms);
        release_connection(connection);
        return result;
    }

    bool client_send_fd(uint32_t code, const std::vector<uint8_t> &body, int fd,
                        std::vector<uint8_t> *reply, int timeout_ms)
    {
        if (fd < 0)
        {
            return false;
        }
        Connection *connection = current_connection();
        if (connection == nullptr)
        {
            return false;
        }
        const bool result = request(*connection, code, body, reply, timeout_ms, fd);
        release_connection(connection);
        return result;
    }

    // ----------------------------------------------------------------------
    // 服务端公开接口
    // ----------------------------------------------------------------------

    bool server_start(uint32_t uid, Dispatch dispatch)
    {
        ServerState &state = server_state();
        {
            std::lock_guard<std::mutex> lock(state.mutex);
            if (state.listen_fd >= 0)
            {
                state.dispatch = dispatch;
                return true;
            }
            if (dispatch == nullptr)
            {
                return false;
            }
        }

        struct sockaddr_un address
        {
        };
        const socklen_t address_length = make_address(static_cast<int32_t>(uid), &address);
        if (address_length == 0)
        {
            return false;
        }

        const int fd = create_socket(SOCK_SEQPACKET);
        if (fd < 0)
        {
            LOGW("link-sock: unable to create the listening socket (%d)", errno);
            return false;
        }
        if (bind(fd, reinterpret_cast<struct sockaddr *>(&address), address_length) != 0)
        {
            LOGW("link-sock: unable to bind the abstract address (%d)", errno);
            close(fd);
            return false;
        }
        if (listen(fd, 64) != 0)
        {
            LOGW("link-sock: unable to listen (%d)", errno);
            close(fd);
            return false;
        }

        {
            std::lock_guard<std::mutex> lock(state.mutex);
            state.listen_fd = fd;
            state.uid = static_cast<int32_t>(uid);
            state.dispatch = dispatch;
            state.running = true;
        }

        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        pthread_attr_setstacksize(&attr, 128 * 1024);
        const int result = pthread_create(&state.thread, &attr, &accept_loop, &state);
        pthread_attr_destroy(&attr);
        if (result != 0)
        {
            LOGW("link-sock: unable to create the accept thread (%d)", result);
            std::lock_guard<std::mutex> lock(state.mutex);
            state.running = false;
            close(state.listen_fd);
            state.listen_fd = -1;
            return false;
        }
        {
            std::lock_guard<std::mutex> lock(state.mutex);
            state.thread_started = true;
        }
        LOGI("link-sock: listening on the abstract namespace (uid=%u)", uid);
        return true;
    }

    void server_stop()
    {
        ServerState &state = server_state();
        std::vector<Connection *> connections;
        {
            std::lock_guard<std::mutex> lock(state.mutex);
            state.running = false;
            if (state.listen_fd >= 0)
            {
                close(state.listen_fd);
                state.listen_fd = -1;
            }
            for (auto &peer : state.peers)
            {
                if (peer->connection != nullptr)
                {
                    connections.push_back(peer->connection);
                    peer->connection = nullptr;
                }
            }
            state.peers.clear();
        }
        for (Connection *connection : connections)
        {
            close_connection(*connection);
            release_connection(connection);
        }
    }

    void server_set_peer_gone(PeerGone callback)
    {
        ServerState &state = server_state();
        std::lock_guard<std::mutex> lock(state.mutex);
        state.gone = callback;
    }

    bool server_has_peer(int32_t pid)
    {
        Connection *connection = find_connection(pid);
        if (connection == nullptr)
        {
            return false;
        }
        release_connection(connection);
        return true;
    }

    bool server_request(int32_t pid, uint32_t code,
                        const std::vector<uint8_t> &body, std::vector<uint8_t> *reply,
                        int timeout_ms)
    {
        Connection *connection = find_connection(pid);
        if (connection == nullptr)
        {
            return false;
        }
        const bool result = request(*connection, code, body, reply, timeout_ms);
        release_connection(connection);
        return result;
    }

    bool server_send_fd(int32_t pid, uint32_t code, const std::vector<uint8_t> &body, int fd,
                        std::vector<uint8_t> *reply, int timeout_ms)
    {
        if (fd < 0)
        {
            return false;
        }
        Connection *connection = find_connection(pid);
        if (connection == nullptr)
        {
            return false;
        }
        const bool result = request(*connection, code, body, reply, timeout_ms, fd);
        release_connection(connection);
        return result;
    }

} // namespace box::link::sock
