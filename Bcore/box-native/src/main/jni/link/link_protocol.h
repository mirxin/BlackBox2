#ifndef BOX_LINK_LINK_PROTOCOL_H
#define BOX_LINK_LINK_PROTOCOL_H

// link 协议：进程身份、运行时配置、事务码、线格式上限。
//
// 纯 header，客户端（libvmpreload.so）与服务端（libbmlink.so）各编译一份，不跨
// DSO 共享符号 —— 两个库可能同时出现在一个进程里（服务进程自己也是普通应用
// 进程），共享可变全局符号只会让两边互相踩。
//
// 传输层只有一套：AF_UNIX SOCK_SEQPACKET 抽象命名空间（见 link_socket.h），
// 地址仅由 uid 推导（\0blackbox.link.<uid>），不依赖任何环境变量。
//
// 为什么没有 binder：native 侧要当服务端就得先拿到一个 AIBinder*，而拿到它的
// 唯一途径是 AIBinder_fromJavaBinder（需要 ART）或 servicemanager 注册（需要
// servicemanager:service_manager add 权限，应用域没有）。binder 句柄只能由内核
// 在 binder 事务里翻译，不能经 SCM_RIGHTS 传递；fork 出来的子进程也不能继续用
// 继承来的 /dev/binder（binder_proc 是 per-open 的）。所以纯 native 进程
// （ProcessBuilder 起的 ls/sh/toybox）永远拿不到第一个 AIBinder，binder 无法
// 覆盖全部进程 —— 这正是 link 存在的场景，因此控制面统一走 socket。

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace box::link
{

    // 协议版本：两端不一致直接拒绝注册，避免线格式漂移后互相解读错位。
    //
    // 2：注册请求从 "hasIdentity + [ClientInfo]" 改为单个 vpid，回包在 RemoteConfig
    //    之前追加解析好的 ClientInfo（service 按 vpid 发放 clientconfig）。
    // 3：注册回包里的「隐藏 so 名单」升级成完整的框架配置（LibrarySets：隐藏 / 自身 /
    //    shim / 自有目录四份表），见 config/framework_config.h。
    // 4：ClientInfo 精简（去掉与 vuid 恒等的 uid、以及可由宿主 uid 推导的 baseVUid，
    //    新增 parentVpid），注册请求增加「我报的是自己的 vpid 还是父进程的 vpid」标志，
    //    由 service 给子孙进程单独分配 vpid。
    constexpr int32_t kProtocolVersion = 4;

    // 「没有父进程」的 parentVpid：虚拟应用主进程（由宿主 stub 直接拉起来的那个）
    // 一律是它。子孙进程的 parentVpid 指向分配它 vpid 的那个进程。
    constexpr int32_t kRootParentVpid = -1;

    // 事务码。方向由「谁发起」决定，因此同一个码在两个方向上含义一致
    // （例如 kSockInvoke 无论谁发都是"调对方函数"）。
    enum SockCode : uint32_t
    {
        // 客户端 → 服务端，连接后的第一条消息。
        //   in : i32 version, i32 vpid, i32 isChild
        //   out: i32 result, ClientInfo, i32 hasSets, RemoteConfig, [LibrarySets]
        //
        // vpid 是身份键，但含义由 isChild 决定：
        //   * isChild == 0：这是本进程**自己**的 vpid（虚拟应用主进程，由
        //     VMCore.native_setVpid 从 clientconfig 拿到）。service 据此查 ProcessRecord，
        //     把完整 clientconfig 一次性发回。
        //   * isChild == 1：这是本进程**父进程**的 vpid（exec 继承来的 BOX_VPID，
        //     或者 fork 之后继承的状态）。它自己还没有 vpid，service 查父记录、从
        //     子进程池分配一个新的 vpid、登记一条子孙记录，再把新生成的 clientconfig
        //     发回 —— 回包里的 vpid / parentVpid 就是分配结果。
        //
        // 客户端拿到回包之后才继续后续的 preload 模块（见 preload.cpp / link_client.cpp）。
        //
        // 配置与框架名单刻意随这条回包一起返回，而不是注册成功后再单独推一次：
        // 本函数跑在对端连接的读线程上，再发同步请求没人会读回包（必然等满超时）。
        kSockRegister = 1,
        // 双向。in: i32 functionId, byte[] payload  out: i32 status, byte[] reply
        kSockInvoke = 4,
        // 服务端 → 客户端。in: (空)  out: i32 result
        kSockQuit = 5,
        // 服务端 → 客户端。in: string[] libraries  out: i32 result, i32 appliedCount
        kSockSetHiddenLibraries = 6,
        // 服务端 → 客户端。in: RemoteConfig  out: i32 result
        kSockSetClientConfig = 7,
        // 双向。in: (空)  out: (空)。附带 SCM_RIGHTS 传一个共享内存 fd：
        // 发送方把自己要写的区域交给对方只读映射（数据面，见 link_shm.h）。
        kSockAttachRegion = 8,
        // 服务端 → 客户端。in: LibrarySets  out: i32 result, i32 appliedCount
        //
        // 与 kSockSetHiddenLibraries 的区别：那条只换「隐藏」一份表（宿主侧
        // setHiddenLibraries 用），本条换整份框架配置（四份表一起，注册回包同构）。
        kSockSetLibrarySets = 9,
        // 保留给回复消息（link_socket.cpp 内部使用），业务不直接发。
        kSockReply = 0,
    };

    // 统一的结果码：负数一律是错误，非负按各自语义解释。
    enum ResultCode : int32_t
    {
        kOk = 0,
        kErrUnavailable = -1,
        kErrBadArgument = -2,
        kErrTooLarge = -3,
        kErrRemote = -4,
        kErrPermission = -5,
        kErrVersion = -6,
    };

    // 线格式的硬上限。跨进程缓冲区，必须先在本地把长度卡住再接。
    constexpr size_t kMaxProcessName = 128;
    constexpr size_t kMaxPackageName = 256;
    constexpr size_t kMaxPrefix = 512;
    // LibrarySets 线上格式的 presence 位：置位的桶才带一份 string[]，未置位表示
    // 「这一桶不下发、对端保持当前值」。见 link_wire.h 的 library_sets。
    constexpr int32_t kLibrarySetHidden = 1 << 0;
    constexpr int32_t kLibrarySetSelf = 1 << 1;
    constexpr int32_t kLibrarySetShim = 1 << 2;
    constexpr int32_t kLibrarySetDirectories = 1 << 3;

    // 与 config/framework_config.h 的 kMaxLibraries 保持一致：下发的四份表都按它卡。
    constexpr size_t kMaxHiddenLibraries = 64;
    constexpr size_t kMaxOwnedDirectories = 16;
    constexpr size_t kMaxDirectoryLength = 512;
    constexpr size_t kMaxLibraryName = 128;
    constexpr size_t kMaxWireString = 1024;
    constexpr size_t kMaxRegisteredClients = 512;

    // 单次函数调用的载荷上限。
    constexpr size_t kMaxPayload = 64 * 1024;

    // 消息体超过这个长度就走共享内存（数据面），否则内联在 socket 消息里。
    // 内联路径永远是可用的兜底：共享内存建不起来（低版本 ashmem 不可用等）时
    // 只是退回全内联，不会失败。
    constexpr size_t kInlineLimit = 1024;

    // 进程身份。字段顺序即线格式顺序，读写必须严格对称。
    struct ClientInfo
    {
        int32_t pid = 0;
        int32_t vpid = 0;
        // 父进程的 vpid。虚拟应用主进程没有父进程，这里必须是 kRootParentVpid。
        int32_t parentVpid = kRootParentVpid;
        int32_t vuid = 0;
        int32_t userId = 0;
        char packageName[kMaxPackageName] = {};
        char processName[kMaxProcessName] = {};
    };

    // 服务端下发到子进程的运行时配置。与 ClientInfo 分开：ClientInfo 是"我是谁"，
    // RemoteConfig 是"你该按什么参数工作"（io 重定向根、宿主包名等）。
    struct RemoteConfig
    {
        int32_t userId = 0;
        int32_t vpid = 0;
        char packageName[kMaxPackageName] = {};
        char internalPrefix[kMaxPrefix] = {};
        char externalPrefix[kMaxPrefix] = {};
        char hostPackage[kMaxPackageName] = {};
    };

    // 有长度上限的字符串拷贝（源不是 C 字符串时用，例如从环境变量里切出来的
    // 字段，后面紧接着下一个字段）。
    inline void copy_truncated_span(char *destination, size_t size, const char *source,
                                    size_t source_length)
    {
        if (destination == nullptr || size == 0)
        {
            return;
        }
        if (source == nullptr)
        {
            destination[0] = '\0';
            return;
        }
        size_t length = source_length;
        if (length >= size)
        {
            length = size - 1;
        }
        memcpy(destination, source, length);
        destination[length] = '\0';
    }

    inline void copy_truncated(char *destination, size_t size, const char *source)
    {
        if (destination == nullptr || size == 0)
        {
            return;
        }
        if (source == nullptr)
        {
            destination[0] = '\0';
            return;
        }
        size_t length = strlen(source);
        if (length >= size)
        {
            length = size - 1;
        }
        memcpy(destination, source, length);
        destination[length] = '\0';
    }

} // namespace box::link

#endif // BOX_LINK_LINK_PROTOCOL_H
