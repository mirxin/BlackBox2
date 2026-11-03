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
inline constexpr InlineFramework kInlineFramework = InlineFramework::kShadowhook;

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

inline constexpr PltFramework kPltFramework = PltFramework::kNone;

// ---------------------------------------------------------------------------
// 两条腿如何配合
// ---------------------------------------------------------------------------
//
// 只配一个槽位：只有那条腿生效，装不上就装不上（不会改用另一个库）。
//
// 两个都配：两条腿都装，覆盖彼此空隙 —— PLT 负责新加载访客 so 的 GOT 槽，inline
// 补上「库内直接调用 / dlsym 指针 / 宿主自身」。总是先装 inline：函数入口一旦被
// 改写，PLT 就不能再把 dlsym 地址当原始实现发布（会无限递归），见 hook_backend.cpp。
//
// 例外：单次安装带 force_inline 时只走 inline、不装 PLT（见 HookInstall::force_inline）。

// ---------------------------------------------------------------------------
// PLT 腿的作用范围
// ---------------------------------------------------------------------------
//
//   false（默认）：只给应用 / 访客的 so 打补丁；
//   true         ：所有已加载 + 之后加载的 ELF，包括系统库与宿主自身。
// 当前值：全量（与 PLT 腿关闭时的进程级语义对齐）。
inline constexpr bool kPltScopeAll = true;

}  // namespace box::hook::config

#endif  // BOX_HOOK_HOOK_CONFIG_H
