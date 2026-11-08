#ifndef BOX_PRELOAD_PRELOAD_H
#define BOX_PRELOAD_PRELOAD_H

// 通用 preload 入口。
//
// 背景：
//   - 本框架只编译进 libvmpreload.so；
//   - 访客原生进程由宿主的 exec hook 通过 LD_PRELOAD 注入 libvmpreload.so，
//     其构造函数在 main() 之前触发初始化；
//   - 宿主进程加载 libvmcore.so 时，其 DT_NEEDED 会一并把 libvmpreload.so
//     载入宿主进程，再由 JNI 入口显式触发一次初始化。
//   两者跑的是同一份实现，各功能模块（io / hide / syscall ...）
//   只需要暴露一个无参回调并在此注册，即可被 preload 阶段拉起。
//
// 线程安全：
//   - register_module() 可在任意时机由任意线程调用；
//   - run() 幂等，重复调用只在首次真正执行回调。
namespace box::preload {

// 模块初始化回调。
using InitCallback = void (*)();

// 注册一个 preload 初始化回调。
// name 仅用于日志；priority 数值越小越先执行，默认 100。
void register_module(const char *name, InitCallback callback, int priority = 100);

// 依次执行所有已注册的模块初始化。
// 首次调用返回实际执行的回调数量；重复调用不做任何事并返回 0。
int run();

// 当前进程是否被显式要求执行 preload 初始化。
// 判定依据是唯一的引导变量 BOX_VPID（一个十进制 vpid）：只有被 exec 注入它的虚拟进程
// 才会在构造函数里自动跑 preload。宿主 / zygote fork 出来的进程改由 JNI 入口触发。
bool is_enabled();

}  // namespace box::preload

#endif  // BOX_PRELOAD_PRELOAD_H
