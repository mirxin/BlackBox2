#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <vector>

#include "crc/crc_init.h"
#include "hide/hide_init.h"
#include "io/io_hook.h"
#include "log.h"
#include "preload.h"
#include "syscall/syscall_hook.h"

// 通用 preload 入口（只编译进 libvmpreload.so）。
//
// 访客原生进程：Dobby 的 inline hook 只作用于“安装 hook 的那个进程镜像”。
// 宿主 exec 出 guest 的 bash 之后，那是一个全新的进程镜像，宿主的 hook 全部消失。
// 于是 bash 自己 stat("/data/data/com.termux/files/usr/bin/id") 会失败，报
// "command not found"（exit 127）。因此需要覆盖 guest 进程的模块都在本库中，由宿主
// 的 exec hook 通过 LD_PRELOAD 注入到每个访客进程；本库的构造函数在 main() 之前执行
// 所有已注册模块的初始化，后续访客进程再依次继承 LD_PRELOAD，形成链式覆盖。
//
// 宿主进程：libvmcore.so 通过 DT_NEEDED 加载本库，但宿主不会 LD_PRELOAD 本库，所以
// 业务模块（hide/io 等）仍由 BOX_VM_PRELOAD 开关控制，宿主改由 JNI 入口显式调用
// box::preload::run()，与访客共用同一套回调（同一份代码，不再重复编译）。
// 例外是终止接收者（quit）：它必须无条件安装，理由见文件末尾 vm_preload_init() 的注释。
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
//   quit 最先装好终止广播接收者：它必须早于任何可能让进程“卡死/顽固”的模块，
//     否则宿主广播过来时本进程还没装 handler，就只能靠 SIGRT 默认动作（也可能被杀，
//     但会退化成普通终止，拿不到我们想要的 native crash）；
//   fatal 接住致命信号（越早装越能覆盖 ACE/mod 之后的 sigaction 注册）；
//   hide 先装 /proc/self/maps 过滤，之后的 io/syscall 才能看到隐藏后的映射视图；
//   syscall 最后挂 vApp SO 加载监听。
void register_builtin_modules() {
    static std::once_flag once;
    std::call_once(once, []() {
        register_module("hide", &box::hide::preload_init, 100); //会有严重问题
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
    for (const ModuleEntry &module : modules) {
        LOGI("preload: initializing module %s (priority=%d)", module.name, module.priority);
        module.callback();
    }
    return static_cast<int>(modules.size());
}

bool is_enabled() {
    const char *enabled = getenv("BOX_VM_PRELOAD");
    return enabled != nullptr && strcmp(enabled, "1") == 0;
}

}  // namespace box::preload

// 访客进程的 preload 入口。构造函数在 main() 之前运行，因此这里只做必须早于
// guest 业务代码的安装动作。
//
// 注意：终止指令的接收能力（信号处理者 + 控制通道）必须**无条件**安装，不能用
// BOX_VM_PRELOAD 做门控。原因：
//   - vApp 通过 exec 拉起的原生进程（例如 `Runtime.exec("sleep 1000")`）环境块可能
//     被脚本/加固框架清空或改写，此时 LD_PRELOAD 已经把本库映射进内存，但
//     BOX_VM_PRELOAD 标记可能已经不在，按标记门控就会漏装接收者，
//     这类进程于是既不崩、又顽固地活着；
//   - 本库出现在进程内存里，本身就是“这是一次被我们注入的执行”的最强证据。
// 宿主进程同样会执行到这里（它也是被 System.loadLibrary 加载的），无需区分：
// install_receiver() 内部会自行判定自己该当控制通道的服务端还是客户端。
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
