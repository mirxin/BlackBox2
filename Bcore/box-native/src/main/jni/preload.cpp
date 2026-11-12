#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <vector>

#include "crc/crc_init.h"
#include "hide/hide_init.h"
#include "hook/hook_backend.h"
#include "io/io_hook.h"
#include "link/link_client.h"
#include "log.h"
#include "preload.h"
#include "syscall/syscall_hook.h"
#include "vm_vpid.h"

// 通用 preload 入口（只编译进 libvmpreload.so）。
//
// 访客原生进程：Dobby 的 inline hook 只作用于“安装 hook 的那个进程镜像”。
// 宿主 exec 出 guest 的 bash 之后，那是一个全新的进程镜像，宿主的 hook 全部消失。
// 于是 bash 自己 stat("/data/data/com.termux/files/usr/bin/id") 会失败，报
// "command not found"（exit 127）。因此需要覆盖 guest 进程的模块都在本库中，由宿主
// 的 exec hook 通过 LD_PRELOAD 注入到每个访客进程；本库的构造函数在 main() 之前执行
// 所有已注册模块的初始化，后续访客进程再依次继承 LD_PRELOAD，形成链式覆盖。
//
// 宿主进程 / zygote fork 出来的 ART 进程：libvmcore.so 通过 DT_NEEDED 加载本库，
// 但它们没有 BOX_VPID，所以构造函数直接返回，改由 JNI 入口（VMCore.native_initPreload）
// 显式调用 box::preload::run()，与访客共用同一套回调（同一份代码，不再重复编译）。
//
// 已移除的模块：早期还有 quit（终止广播接收者）与 fatal（致命信号接管），两者都
// 属于“无条件安装、不受门控”的特例。现在终止走的是宿主侧
// ProcessCore 的常规 kill 路径，fatal 的职责由 io/crc 中的崩溃日志埋点承担，所以
// 这两个模块连同它们的特例逻辑一起删掉了；本文件不再有任何绕过门控的入口。
namespace box::preload {
namespace {

struct ModuleEntry {
    const char *name;
    InitCallback callback;
    int priority;
};

// 这几个容器必须“永不析构”。本库会被 LD_PRELOAD 进访客进程（bash 等），访客进程
// 退出时 __cxa_finalize 会依次调用本库注册的析构器；一旦这些析构器在 fork 出来的
// 父子进程里各跑一遍（或同一进程里被跑两遍），bionic 的 FORTIFY 会直接
// "pthread_mutex_destroy called on a destroyed mutex" 并 SIGABRT，访客进程退出码
// 就变成 134，Termux 的 bootstrap 第二阶段因此判失败。泄漏一个 mutex/vector 的
// 代价可以忽略，所以这里把对象放在堆上，且静态指针本身不参与析构。
std::mutex &registry_mutex() {
    static std::mutex *mutex = new std::mutex();
    return *mutex;
}

std::vector<ModuleEntry> &registry() {
    static std::vector<ModuleEntry> *modules = new std::vector<ModuleEntry>();
    return *modules;
}

bool &has_run() {
    static bool ran = false;
    return ran;
}

// 内置模块。priority 越小越先执行：
//   link  是必须组件，排在最前：它拿 BOX_VPID 向宿主 link service 注册、阻塞到
//         clientconfig（目录前缀 / user id / 宿主包名 / 身份）下发为止，之后才轮到
//         其它模块。io 的路径重定向配置就来自这里，所以 link 必须先落定。
//   hide 先装 /proc/self/maps 过滤，之后的 io/syscall 才能看到隐藏后的映射视图；
//   io 依赖 hide 已就绪的映射视图（配置由 link 提前注入，见上一段）；
//   syscall 挂 vApp SO 加载监听；
//   crc 依赖 hide 的 read hook 与 io/syscall 的既有 hook 布局，必须排在它们之后。
//
// 以前 link 排在最后（500）是因为它要接管 hide 的 maps 行过滤器。现在提前到 0 也安全：
// link 下发隐藏名单时只往 hide 的原子槽里写函数指针（见 link_hidden.cpp），hide 无论
// 何时安装 read hook，读到的都是这份过滤器。
void register_builtin_modules() {
    static std::once_flag once;
    std::call_once(once, []() {
        register_module("link", &box::link::preload_init, 0);
        // hide 只改“视图”，不碰真实内存布局；具体做哪几项由 hide_policy 决定
        // （默认不含 VMA 合并 / 内存替换 / 整条删模块，那三项会破坏扫描器看到的
        // 映射拓扑）。装完 map hider 之后它会自检视图一致性，不一致就自动降级。
        register_module("hide", &box::hide::preload_init, 100);
        register_module("io", &box::io::preload_init, 200);
        register_module("syscall", &box::syscall_hook::preload_init, 300);
        // crc 依赖 hide 的 read hook（挂 read sink）与 io/syscall 的既有 hook
        // 布局，必须排在它们之后。
        // register_module("crc", &box::crc::preload_init, 400);
    });
}

}  // namespace

void register_module(const char *name, InitCallback callback, int priority) {
    if (callback == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(registry_mutex());
    registry().push_back({name != nullptr ? name : "anonymous", callback, priority});
}

int run() {
    register_builtin_modules();

    std::vector<ModuleEntry> modules;
    {
        std::lock_guard<std::mutex> lock(registry_mutex());
        if (has_run()) {
            LOGD("preload: already executed; skip");
            return 0;
        }
        has_run() = true;
        modules = registry();
    }

    std::stable_sort(modules.begin(), modules.end(),
                     [](const ModuleEntry &lhs, const ModuleEntry &rhs) {
                         return lhs.priority < rhs.priority;
                     });

    // 打印 registry 两个静态对象的地址：访客进程退出时若仍出现
    // "pthread_mutex_destroy called on a destroyed mutex"，把 tombstone 里的互斥锁
    // 地址与这里的地址对照，就能判断被重复析构的到底是不是本库的对象。
    LOGI("preload: running %zu module(s) in pid %d (mutex=%p registry=%p)",
         modules.size(), getpid(), static_cast<void *>(&registry_mutex()),
         static_cast<void *>(&registry()));

    // 后端配置先打一行：后面各模块的安装日志要按它来读（inline 还是 PLT 决定
    // 了「装不上」到底意味着代码页太短还是 GOT 槽没找到）。
    box::hook::log_backend_config();

    // 后端的进程级初始化：PLT 腿要先把 ShadowHook / ByteHook 拉起来，否则第一条
    // hook 会在各模块内部才触发初始化，失败原因埋在业务日志里。这里提前做，失败
    // 也只影响 PLT 腿（各模块随后会看到 install 未生效并打自己的日志）。
    //
    // prepare() 的返回值只描述 PLT 腿是否就绪（没配 PLT 腿时恒为 true）。因此
    // 这里不能再说「改用 inline 继续」——inline 腿完全可能没配。
    if (!box::hook::prepare()) {
        if (box::hook::uses_inline_hook()) {
            LOGW("preload: PLT hook backend is unavailable; continuing with the "
                 "inline backend (%s) only",
                 box::hook::inline_backend_name());
        } else {
            LOGW("preload: PLT hook backend is unavailable and no inline backend "
                 "is configured; hooks will not be installed");
        }
    }

    for (const ModuleEntry &module : modules) {
        LOGI("preload: initializing module %s (priority=%d)", module.name, module.priority);
        module.callback();
    }
    return static_cast<int>(modules.size());
}

bool is_enabled() {
    // 引导开关与身份合并成一个变量：只有被 exec 注入 BOX_VPID 的虚拟进程才在构造函数
    // 里自动跑 preload。宿主进程 / zygote fork 出来还没身份的进程没有这个变量，改由
    // JNI 入口（VMCore 的 native_initPreload / native_setVpid）显式触发。
    const char *value = getenv(box::kVpidEnvName);
    if (value == nullptr || value[0] == '\0') {
        return false;
    }
    char *end = nullptr;
    const long parsed = strtol(value, &end, 10);
    return end != value && parsed >= 0;
}

}  // namespace box::preload

// 访客进程的 preload 入口。构造函数在 main() 之前运行，因此这里只做必须早于
// guest 业务代码的安装动作。
//
// 全部模块都受 BOX_VPID 门控，没有例外（早期的 quit/fatal 曾要求无条件安装，
// 那两个模块已删除，见文件开头注释）。宿主进程同样会执行到这里（它也是被
// System.loadLibrary 加载的），但宿主没有 BOX_VPID，于是直接返回，
// 改由 JNI 入口显式调用 box::preload::run()。
extern "C" __attribute__((constructor)) void vm_preload_init() {
    if (!box::preload::is_enabled()) {
        return;
    }
    box::preload::run();
}

// 诊断用：记录本库 fini 被调用的次数。访客进程退出时的
// "pthread_mutex_destroy called on a destroyed mutex" 有两种可能：
//   1. 父/子进程共享了同一份可写映射（hide 模块替换映射时用了 MAP_SHARED）；
//   2. 同一进程里 __cxa_finalize 被跑了两遍，析构器重复执行。
// 如果同一个 pid 打出两次及以上本日志，就是第 2 种；只打一次而进程仍然 abort，
// 则说明互斥锁属于别的 DSO（该地址可与上面 run() 打印的 mutex= 对照）。
extern "C" __attribute__((destructor)) void vm_preload_fini() {
    static std::atomic<int> count{0};
    LOGI("preload: shim fini pid=%d count=%d", getpid(), count.fetch_add(1) + 1);
}
