#ifndef BOX_PRELOAD_PRELOAD_H
#define BOX_PRELOAD_PRELOAD_H

// 通用 preload 入口。
//
// 本框架只编译进 libvmpreload.so：宿主的 exec hook 通过 LD_PRELOAD 把它注入访客原生
// 进程，构造函数在 main() 之前触发初始化；宿主进程加载 libvmcore.so 时也会因 DT_NEEDED
// 带进来，再由 JNI 入口显式触发一次。两条路径跑同一份实现，各功能模块只需暴露一个无参
// 回调并在此注册。
//
// 线程安全：register_module() 任意线程任意时机可调；run() 幂等，回调只在首次真正执行。
namespace box {

class Preload {
public:
    using InitCallback = void (*)();

    // name 仅用于日志；priority 数值越小越先执行，默认 100。
    static void register_module(const char *name, InitCallback callback, int priority = 100);

    // 依次执行所有已注册的模块初始化。首次调用返回执行的回调数量，重复调用返回 0。
    static int run();

    // 当前进程是否被显式要求执行 preload 初始化：唯一判据是引导变量 BOX_VPID（十进制
    // vpid），只有被 exec 注入它的虚拟进程才在构造函数里自动跑。宿主 / zygote fork 出来
    // 的进程改由 JNI 入口触发。
    static bool is_enabled();
};

}  // namespace box

#endif  // BOX_PRELOAD_PRELOAD_H
