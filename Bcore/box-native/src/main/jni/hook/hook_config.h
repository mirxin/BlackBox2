#ifndef BOX_HOOK_HOOK_CONFIG_H
#define BOX_HOOK_HOOK_CONFIG_H

// hook 后端的编译期开关。
//
// 这里全部是 constexpr 常量，**不走** CMake 缓存变量或 Gradle 属性：Dobby、
// ByteHook、ShadowHook 三个库无条件编译并链接进 libvmpreload.so，切换后端只改
// 这几个常量再重新编译。改常量不会改变链接结果，只改变哪条腿真的会下 hook。
//
// 为什么不做成构建参数：
//   * 访客进程的 shim 目录是按库名固定解包的（io/exec_shim.cpp 的
//     kShimLibraries）。参数化之后一旦 Gradle 属性与 CMake 缓存不同步，就会出现
//     「链接了却没解包」或「解包了却没链接」这类只在访客进程里才炸的静默失败，
//     排查成本远高于收益；
//   * 两个第三方库都是 prefab AAR，打包成本一次性付出；关掉某条腿只省下几十毫秒
//     的初始化，收益很小。
//
// 三条腿的语义差异（业务层必须知道）：
//   * inline 腿作用范围是进程级的：PLT 跳转、库内直接 bl、dlsym 得到的函数指针
//     全部拦得住，代价是改系统库代码页；
//   * PLT 腿只改「调用者 ELF」的 GOT 槽，不改任何代码字节，但拦不住库内直接调用
//     （例如 libc 里 fopen 直接 call open）与 dlsym 指针；
//   * 两条腿同时开时，PLT 负责访客 so（含之后才 dlopen 进来的），inline 补上剩下
//     的调用点。此时 inline 腿已把函数入口改掉，PLT 腿**不能**再把 dlsym 出来的
//     入口当原始实现发布（会无限递归），见 hook/hook_backend.cpp。
namespace box::hook::config {

// Dobby inline hook：改写目标函数入口的头几个字节，跳进替换实现。
inline constexpr bool kEnableInlineHook = false;

// ByteHook PLT/GOT hook：把「调用者 ELF」的 GOT 槽指向替换实现。
// 依赖 ShadowHook 的 dl-init / dl-fini 回调监视新加载的 ELF，因此
// hook/bytehook/bytehook_backend.cpp 会先调 shadowhook_init()。
inline constexpr bool kEnablePltHook = true;

// PLT 腿的作用范围：
//   false（默认）只给应用 / 访客的 so 打补丁（/virtual/data/app/<pkg>/lib 等）；
//   true        所有已加载 + 之后加载的 ELF，包括系统库与宿主自身。
//
// 打开后系统库的 GOT 也会被改写，出问题时最难定位来源，默认关闭。
inline constexpr bool kPltScopeAll = false;

}  // namespace box::hook::config

#endif  // BOX_HOOK_HOOK_CONFIG_H
