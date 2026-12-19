#include <pthread.h>
#include <stdlib.h>
#include <unistd.h>

#include "config/config.h"
#include "exec/exec.h"
#include "hide/hide.h"
#include "hook/hook.h"
#include "io/io.h"
#include "link/link.h"
#include "log.h"
#include "preload.h"
#include "syscall/syscall.h"
#include "vm_vpid.h"

// 预加载初始化入口。
//
// 模块只在下面 box_preload_run() 里按固定顺序直接调用各自的初始化函数，不再维护
// 名字 / 回调 / 优先级组成的注册表：模块集合是编译期固定的五个，注册表带来的动态
// 分配、排序、加锁全是白付的开销。执行顺序就是代码顺序，改顺序改代码即可。
//
// 顺序约束（仅在需要"为什么是这个顺序"时读）：
//   link    必须最先，且内部阻塞到 clientconfig 下发 —— 其余模块都依赖它的配置；
//   hide    次之，提供后续模块复用的 hide/read hook 基础；
//   io      再次，安装文件重定向 hook；
//   exec    紧随 io：execve 的 hook 独立于 io 的表，但它读 io 的重定向快照、
//           并在 io 已装好其它 hook 的调用布局上工作；
//   syscall 最后，在已有的 hook 布局之上安装系统调用层拦截。
// crc 刻意不在此列：它从未被启用过（box_crc_preload_init 没有调用点），要启用是
// 独立的行为变更，不是这里的重排。

// 幂等用一把只保护"是否已执行"标志的锁，而不是 pthread_once：本库会被 LD_PRELOAD 进
// 会 fork 的访客进程，fork 恰好落在初始化途中时 pthread_once 的子进程会永久卡在
// in-progress 状态；这里锁只在翻转标志的瞬间持有，回调在锁外跑（与旧实现一致）。
static pthread_mutex_t g_run_mutex = PTHREAD_MUTEX_INITIALIZER;
static bool g_has_run = false;

static void run_modules(void) {
    LOGI("preload: initializing modules in pid %d", (int)getpid());

    box_hook_log_config();
    if (!box_hook_prepare()) {
        LOGW("preload: PLT hook backend unavailable; inline backend (%s) only",
             box_hook_inline_backend_name());
    }

    LOGI("preload: initializing module link");
    box_link_preload_init();

    LOGI("preload: initializing module hide");
    box_hide_preload_init();

    LOGI("preload: initializing module io");
    box_io_preload_init();

    LOGI("preload: initializing module exec");
    box_exec_preload_init();

    LOGI("preload: initializing module syscall");
    box_syscall_preload_init();
}

int box_preload_run(void) {
    pthread_mutex_lock(&g_run_mutex);
    if (g_has_run) {
        pthread_mutex_unlock(&g_run_mutex);
        LOGD("preload: already executed; skip");
        return 0;
    }
    g_has_run = true;
    pthread_mutex_unlock(&g_run_mutex);

    run_modules();
    return BOX_PRELOAD_MODULE_COUNT;
}

// The preload process(client-subprocess) have `BOX_VPID` env variable, but the client-process doesn't
bool box_preload_is_enabled(void) {  // is_client-subprocess
    const char *value = getenv(BOX_PRELOAD_VPID_ENV_NAME);
    if (value == NULL || value[0] == '\0') {
        return false;
    }
    char *end = NULL;
    const long parsed = strtol(value, &end, 10);
    return end != value && parsed >= 0;
}

// ABI：宿主 exec hook 依赖这个符号名把构造函数指过来，改名即失效。
//
// 注意执行时机：non-Java exec 子进程里本函数是 .init_array 中段的一项，早于同一
// DSO 中其它翻译单元的 C++ 静态构造器（`_GLOBAL__sub_I_*`）。它调用的模块不得依赖
// 命名空间作用域且带动态初始化的 C++ 对象（例如 lsplt.cc 的 list/map），这类状态
// 一律用函数内静态（首次使用时构造）。
__attribute__((constructor)) void vm_preload_init(void) {
    if (!box_preload_is_enabled()) {
        return;
    }
    box_preload_run();
}
