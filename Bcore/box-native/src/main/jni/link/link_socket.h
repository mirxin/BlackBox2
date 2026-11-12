#ifndef BOX_LINK_LINK_SOCKET_H
#define BOX_LINK_LINK_SOCKET_H

// 传输层：AF_UNIX / SOCK_SEQPACKET 抽象命名空间。
//
// 为什么用它（而不是 binder 或 socketpair）：
//   box-native 的 libvmpreload.so 会被 LD_PRELOAD 进「访客进程及其所有子孙进程」，
//   其中大量进程根本没有 ART —— 访客用 ProcessBuilder 起一个 `ls -la /`，这个 ls
//   进程里没有 JavaVM，也不会走任何 Java 代码，因此任何需要 ART 引路的通道都覆盖
//   不到它；而纯 native 的进程也拿不到第一个 AIBinder（servicemanager 注册需要
//   应用域没有的 SELinux 权限，binder 句柄又不能经 SCM_RIGHTS 传递，fork 继承的
//   /dev/binder 也因 binder_proc 是 per-open 而不可复用）。
//
// 所以这里就一条纯 native 通道：
//   * 地址只由 getuid() 推导（抽象命名空间，不落文件系统、不需要任何环境变量），
//     与宿主同 uid 的所有进程天然能找对地方；
//   * 服务端用 SO_PEERCRED 拿内核给出的 pid/uid，再问宿主注册的解析器（或沿
//     /proc/<pid>/stat 的 ppid 往上找已注册的虚拟进程祖先），把这个 native 子进程
//     挂到正确的 ClientInfo / RemoteConfig 下（ls 因此也能拿到正确的目录前缀）；
//   * 消息是长度自描述的小端字节流（见 link_wire.h），双向 request/reply，
//     支持服务端主动下发（自杀 / hide 名单 / 配置）与反向函数调用；
//   * 消息可附带一个 fd（SCM_RIGHTS），数据面因此能挂共享内存（见 link_shm.h）。
//
// 控制面（注册、配置、自杀）走 socket 本身；数据面（大载荷函数调用）走共享内存，
// 小载荷仍内联在消息里，共享内存建不起来时全部退回内联，功能不受影响。

#include <cstddef>
#include <cstdint>
#include <vector>

#include "config/framework_config.h"
#include "link_protocol.h"

namespace box::link::sock
{

    // 回复消息专用的事务码。请求的方向由消息里另一个字段（code）决定，回复统一用
    // 这个 code + requestId 关联，这样同一条连接上可以并发收发。
    constexpr uint32_t kReplyCode = 0;

    // 一条消息的处理回调。body 是去掉 (code, requestId) 之后的负载；返回 true 时
    // 若 reply 非空则为回包内容。peer_pid 是本条连接的对端 pid（内核可信）。
    //
    // fd 是随消息经 SCM_RIGHTS 传过来的文件描述符（共享内存数据面用），没有则
    // 为 -1。**收到 fd 时所有权归回调**：要么自己 close，要么交给 shm::attach
    // （它映射完就会 close）。回调返回 false 时由本层负责关闭它。
    using Dispatch = bool (*)(int32_t peer_pid, uint32_t code, const uint8_t *body,
                              size_t size, int fd, std::vector<uint8_t> *reply);

    // 对端断开时回调（服务端用它清理注册表）。可为 nullptr。
    using PeerGone = void (*)(int32_t peer_pid);

    // 注册成功后的回调：service 按 vpid 下发的完整身份 + 运行期配置 + 框架自有 native
    // 制品名单（隐藏 / 自身 / shim / 自有目录）。本进程从 preload 起就要按
    // 它过滤 /proc/self/maps，所以由实现方应用，socket 层不关心这些模块的存在。
    // 在后台线程里执行，实现必须无锁、不做阻塞调用。可为 nullptr。
    using Registered = void (*)(const ClientInfo &info, const RemoteConfig &config,
                                const box::config::LibrarySets &library_sets);

    // ------------------------------------------------------------------
    // 客户端（访客进程侧，包括没有 ART 的 native 子进程）
    // ------------------------------------------------------------------

    // 启动后台连接线程。本函数立即返回，不阻塞调用方：连不上服务端就按退避重试，
    // 直到进程消失，或者服务端明确回答"这个 vpid 不属于任何虚拟应用"。
    // 返回 false 只表示线程没起来。重复调用是幂等的。
    //
    // seed 里只需要 vpid（pid 由实现补齐）。身份与配置全部由 service 按 vpid 下发，
    // 客户端不再自报包名 / vuid 之类的提示。
    //
    // report_as_child 决定 seed.vpid 的语义：
    //   * false —— 这是本进程**自己**的 vpid（{@code VMCore.native_setVpid} 从 clientconfig
    //     拿到的值）。service 按它查 ProcessRecord，回包就是本进程的身份。
    //   * true  —— 这是本进程**父进程**的 vpid（从 BOX_VPID 继承来的，或者 fork 继承
    //     来的）。本进程还没有自己的 vpid，service 会新分配一个、登记子孙记录，并把
    //     分配结果放在回包里。注册成功后标志自动落回 false。
    bool client_start(const ClientInfo &seed, bool report_as_child, Dispatch dispatch,
                      Registered on_registered);

    // 阻塞等待首次 clientconfig 下发（on_registered 已经执行完毕）。
    //
    // preload 用它在 link 模块里等 service 下发配置，拿到之后才继续安装其它 hook。
    // 返回 false 表示超时或对端拒绝；调用方应降级继续（不能让进程永久卡住）。
    bool client_wait_for_first_config(int timeout_ms);

    bool client_connected();

    // 同步请求。reply 可为 nullptr。失败/超时返回 false。
    bool client_request(uint32_t code, const std::vector<uint8_t> &body,
                        std::vector<uint8_t> *reply, int timeout_ms = 800);

    // 随消息把一个 fd 交给对端（SCM_RIGHTS）。成功后 fd 仍归调用方，需要自己
    // close。用于共享内存数据面上报自己的发送区。
    bool client_send_fd(uint32_t code, const std::vector<uint8_t> &body, int fd,
                        std::vector<uint8_t> *reply, int timeout_ms = 800);

    // ------------------------------------------------------------------
    // 服务端（宿主 :black 进程）
    // ------------------------------------------------------------------

    // 在抽象命名空间 \0blackbox.link.<uid> 上监听。幂等。
    // dispatch 为空或监听失败返回 false。
    bool server_start(uint32_t uid, Dispatch dispatch);

    void server_stop();

    void server_set_peer_gone(PeerGone callback);

    bool server_has_peer(int32_t pid);

    // 向一个已注册的连接发起同步请求。对端不存在/超时返回 false。
    bool server_request(int32_t pid, uint32_t code,
                        const std::vector<uint8_t> &body, std::vector<uint8_t> *reply,
                        int timeout_ms = 800);

    // 同上，但随消息附带一个 fd（SCM_RIGHTS）。fd 仍归调用方。
    bool server_send_fd(int32_t pid, uint32_t code, const std::vector<uint8_t> &body, int fd,
                        std::vector<uint8_t> *reply, int timeout_ms = 800);

} // namespace box::link::sock

#endif // BOX_LINK_LINK_SOCKET_H
