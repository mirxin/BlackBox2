#ifndef BOX_HOOK_HOOK_CONFIG_H
#define BOX_HOOK_HOOK_CONFIG_H

// hook 后端的编译期开关。
//
// 两个互相独立的槽位，各自选一个实现：
//   inline   : 无 / Dobby / ShadowHook —— 改写函数入口，进程级生效（PLT 跳转、
//              库内直接 bl、dlsym 指针都拦得住），代价是改代码页。
//   PLT/GOT  : 无 / ByteHook —— 只改「调用者 ELF」的 GOT 槽，不改代码字节。
//
// 全部是 constexpr 常量，不走 CMake/Gradle：三个库无条件链接进 libvmpreload.so，
// 切换后端只改这几个常量重编。若不走构建参数是为了避免「链接了却没解包」之类的
// 静默失败（shim 目录按库名固定解包），且关腿只省几十毫秒初始化，收益很小。
namespace box::hook::config {

// ---------------------------------------------------------------------------
// inline 槽位
// ---------------------------------------------------------------------------
//
// 同一进程只能启用一个 inline 框架：Dobby 与 ShadowHook 都改写函数入口头几个
// 字节，同时开只会互相覆盖补丁。故为单选枚举。
//   kDobby      : DobbyHook + 自生成 trampoline，本项目的既有实现。
//   kShadowhook : shadowhook_hook_func_addr_2（multi 模式），自带 linker 监视；
//                 arm64 入口只写一条 4 字节相对跳转，对被 hook 函数长度要求比
//                 Dobby 宽松（Dobby 需 12/16 字节），但每个 ELF 的 island 空间
//                 有限（4KB 页约 256 点、16KB 页约 1024 点），耗尽后安装失败。
enum class InlineFramework {
    kNone,
    kDobby,
    kShadowhook,
};

// 默认启用 inline 腿。切换后端只改这一行：kNone / kDobby / kShadowhook。
inline constexpr InlineFramework kInlineFramework = InlineFramework::kNone;

// ---------------------------------------------------------------------------
// PLT/GOT 槽位
// ---------------------------------------------------------------------------
//
// 只改「调用者 ELF」的 GOT 槽，不改代码字节；配合 ShadowHook 的 dl-init 监视
// （ByteHook 内部注册），每个新 dlopen 进来的访客 so 在其 constructors 之前被
// 逐个符号打上补丁。ByteHook 依赖 libshadowhook.so，但与 inline 选了哪个框架无关，
// 两个库都无条件链接，这里只决定谁真的下 hook。
enum class PltFramework {
    kNone,
    kBytehook,
};

inline constexpr PltFramework kPltFramework = PltFramework::kBytehook;

// ---------------------------------------------------------------------------
// 两条腿如何配合：PLT 优先，inline 兜底
// ---------------------------------------------------------------------------
//
// 只配一个槽位：只有那条腿生效，装不上就装不上（不会改用另一个库）。
//
// 两个都配（当前默认）：**PLT 是主路径**，inline 只在下面两种情况下使用：
//   1. 单次安装带 force_inline —— 该点必须进程级生效，只走 inline、不装 PLT
//      （见 HookInstall::force_inline）；
//   2. PLT 腿不可用 —— ByteHook 初始化失败、进程里已有人用别的模式 init、或任务
//      登记失败。此时整张表退回 inline，避免「PLT 没起来 → 全部 hook 静默失效」。
//
// 为什么不再两条腿全量叠加：io 一张表就 ~100 个符号，全量 inline 会逐段改写 libc
// 代码页，并吃掉 ShadowHook 每个 ELF 的 island 池（4KB 页约 256 点，见
// InlineFramework::kShadowhook）。PLT 已经覆盖「访客 so 经 GOT 调用」这一绝大多数
// 场景，剩下的进程级调用点由 force_inline 逐个点名即可。
//
// 已知取舍：PLT 腿盖不到「库内直接调用 / dlsym 得到的函数指针」，默认不再叠加 inline
// 之后，这类调用点必须自己标 force_inline —— 例如 io_install.cpp 的 getdents64
// （libc 的 readdir 在内部直接调）与 execve（system()/popen() 在 libc 内部直接调）、
// syscall/hooks/mprotect.cpp、hide/phdr_hider.cpp。
//
// 顺序上的硬约束（只有退回计划里才可能遇到）：同一符号真的两条腿都落地时，inline
// 必须先于 PLT 完成，且 PLT 不得把 dlsym 入口当原始实现发布（入口已被改成跳到替换
// 实现，转发即无限递归）。现在默认配置下普通符号只装 PLT，不会撞上这条。

// ---------------------------------------------------------------------------
// PLT 腿的作用范围
// ---------------------------------------------------------------------------
//
//   false：只给应用 / 访客的 so 打补丁；
//   true ：所有已加载 + 之后加载的 ELF，包括系统库与宿主自身。
// 当前值：全量。PLT 现在是唯一的主路径，范围收窄会直接丢掉「宿主进程 / 系统库
// 发起的调用」那部分拦截（与 kPltScopeAll 的旧语义对齐）。
inline constexpr bool kPltScopeAll = true;

}  // namespace box::hook::config

#endif  // BOX_HOOK_HOOK_CONFIG_H
