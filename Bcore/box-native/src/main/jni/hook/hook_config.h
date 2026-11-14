#ifndef BOX_HOOK_HOOK_CONFIG_H
#define BOX_HOOK_HOOK_CONFIG_H

namespace box::hook::config {

// kDobby 需 12/16 字节补丁空间，kShadowhook 只写 4 字节但 island 池有限，两者互斥；kNone 拒绝一切安装。
enum class InlineFramework {
    kNone,
    kDobby,
    kShadowhook,
};

inline constexpr InlineFramework kInlineFramework = InlineFramework::kDobby;

enum class PltFramework {
    kNone,
    kBytehook,
    kLsplt,
};

inline constexpr PltFramework kPltFramework = PltFramework::kBytehook;

// true = 所有已加载 ELF 的 GOT 都改；false = 只改访客 so 的（caller 过滤）。
inline constexpr bool kPltScopeAll = true;

}  // namespace box::hook::config

#endif  // BOX_HOOK_HOOK_CONFIG_H
