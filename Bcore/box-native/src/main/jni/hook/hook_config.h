#ifndef BOX_HOOK_HOOK_CONFIG_H
#define BOX_HOOK_HOOK_CONFIG_H

// 编译期后端选择。四个库无条件链接，切换只改这里的常量。
namespace box::hook::config {

// 改写函数入口，进程级生效。kDobby 需 12/16 字节补丁空间；kShadowhook 只写 4 字节
// 但 island 池有限。两者互斥。kNone 是配置错误哨兵：分发器拒绝一切安装。
enum class InlineFramework {
    kNone,
    kDobby,
    kShadowhook,
};

inline constexpr InlineFramework kInlineFramework = InlineFramework::kDobby;

// 只改调用者 ELF 的 GOT 槽，不动代码字节。不可用时自动退回 inline。
enum class PltFramework {
    kNone,
    kBytehook,
    kLsplt,
};

inline constexpr PltFramework kPltFramework = PltFramework::kBytehook;

// false 只给应用/访客 so 打补丁，true 覆盖所有已加载与之后加载的 ELF。
inline constexpr bool kPltScopeAll = true;

}  // namespace box::hook::config

#endif  // BOX_HOOK_HOOK_CONFIG_H
