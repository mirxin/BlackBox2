#ifndef BOX_HOOK_HOOK_CONFIG_H
#define BOX_HOOK_HOOK_CONFIG_H

// hook 后端的编译期开关，两个互相独立的槽位：
//   inline   : kDobby / kShadowhook —— 改写函数入口，进程级生效，代价是改代码页。必配。
//   PLT/GOT  : kNone / kBytehook / kLsplt —— 只改调用者 ELF 的 GOT 槽，不改代码字节。可选。
// 四个库无条件链接进 libvmpreload.so，切换后端只改下面几个常量重编。
namespace box::hook::config {

// 同一进程只能启用一个 inline 框架：Dobby 与 ShadowHook 都改写函数入口头几个字节，
// 同时开只会互相覆盖。kShadowhook 只写一条 4 字节相对跳转（Dobby 需 12/16 字节），
// 但每个 ELF 的 island 空间有限（4KB 页约 256 点、16KB 页约 1024 点），耗尽后安装失败。
//
// kNone 只作为「本文件被改错」的哨兵存在：分发器会打一条 LOGE 并拒绝一切安装。
enum class InlineFramework {
    kNone,
    kDobby,
    kShadowhook,
};

inline constexpr InlineFramework kInlineFramework = InlineFramework::kDobby;

// PLT 槽位二选一，两者都只改调用者 ELF 的 GOT：
//   kBytehook —— 自己盯着 GOT、靠 ShadowHook 的 dl-init 监视自动覆盖之后加载的 so；
//                能按 callee 校验槽里原值确实指向目标库。
//   kLsplt    —— 按 (dev, inode) 定位 ELF、显式提交，没有 dl-init 监视，之后加载的 so
//                由本项目的加载观察者补（见 hook/lsplt/lsplt_backend.cpp）；无法校验
//                槽里原值，只按符号名改。
// 两者都不可用时退回 inline，见 hook_backend.cpp 的 install()。
enum class PltFramework {
    kNone,
    kBytehook,
    kLsplt,
};

inline constexpr PltFramework kPltFramework = PltFramework::kBytehook;

// 两条腿的配合：PLT 优先，inline 兜底。
// 只配 inline 槽位时就只有 inline 生效。两个都配（当前默认）时 inline 只用于两种情况：
//   1. 单次安装带 force_inline —— 该点必须进程级生效，只走 inline；
//   2. PLT 腿不可用（init 失败 / 模式冲突 / 任务登记失败）—— 整张表退回 inline，
//      避免「PLT 没起来 → 全部 hook 静默失效」。
// 不全量叠加的原因：io 一张表 ~100 个符号，全量 inline 会改写大量 libc 代码页并耗尽
// ShadowHook 的 island 池。
// 取舍：PLT 盖不到「库内直接调用 / dlsym 得到的函数指针」，这类点必须自己标
// force_inline —— 例如 syscall/hooks/mprotect.cpp、hide/phdr_hider.cpp。
// PLT 腿永远不得把已被改写的入口当原始实现发布（否则转发即无限递归）。

// PLT 腿的作用范围：false 只给应用/访客 so 打补丁，true 覆盖所有已加载与之后加载的 ELF。
// ByteHook 与 LSPlt 两个后端都认这个开关（由分发器各自传下去）。
inline constexpr bool kPltScopeAll = true;

}  // namespace box::hook::config

#endif  // BOX_HOOK_HOOK_CONFIG_H
