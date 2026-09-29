#include <dlfcn.h>

#include <atomic>

#include "hook_slot.h"
#include "io_hook.h"
#include "io_hooks.h"
#include "io_state.h"
#include "log.h"

namespace box::io {
namespace {

// 安装状态：并发调用时只有一个线程真正安装。
enum class InitState {
    kIdle,
    kInstalling,
    kDone,
};

std::atomic<InitState> g_init_state{InitState::kIdle};

void *libc_symbol(void *handle, const char *name) {
    void *symbol = dlsym(handle, name);
    if (symbol == nullptr) {
        LOGW("dlsym libc %s failed: %s", name, dlerror());
    }
    return symbol;
}

void install_all_hooks() {
    void *libc = dlopen("libc.so", RTLD_NOW | RTLD_LOCAL);
    if (libc == nullptr) {
        LOGE("dlopen libc.so failed: %s", dlerror());
        return;
    }

    // 打开/读取
    install_hook_slot(libc_symbol(libc, "open"), hooked_open, g_open, "open");
    install_hook_slot(libc_symbol(libc, "openat"), hooked_openat, g_openat, "openat");
    install_hook_slot(libc_symbol(libc, "fopen"), hooked_fopen, g_fopen, "fopen");

    // 状态/访问
    install_hook_slot(libc_symbol(libc, "access"), hooked_access, g_access, "access");
    install_hook_slot(libc_symbol(libc, "faccessat"), hooked_faccessat, g_faccessat,
                      "faccessat");
    install_hook_slot(libc_symbol(libc, "stat"), hooked_stat, g_stat, "stat");
    install_hook_slot(libc_symbol(libc, "lstat"), hooked_lstat, g_lstat, "lstat");
    install_hook_slot(libc_symbol(libc, "fstatat"), hooked_fstatat, g_fstatat,
                      "fstatat");

    // 删除/重命名/目录
    install_hook_slot(libc_symbol(libc, "unlink"), hooked_unlink, g_unlink, "unlink");
    install_hook_slot(libc_symbol(libc, "unlinkat"), hooked_unlinkat, g_unlinkat,
                      "unlinkat");
    install_hook_slot(libc_symbol(libc, "remove"), hooked_remove, g_remove, "remove");
    install_hook_slot(libc_symbol(libc, "rename"), hooked_rename, g_rename, "rename");
    install_hook_slot(libc_symbol(libc, "renameat"), hooked_renameat, g_renameat,
                      "renameat");
    install_hook_slot(libc_symbol(libc, "mkdir"), hooked_mkdir, g_mkdir, "mkdir");
    install_hook_slot(libc_symbol(libc, "mkdirat"), hooked_mkdirat, g_mkdirat,
                      "mkdirat");
    install_hook_slot(libc_symbol(libc, "rmdir"), hooked_rmdir, g_rmdir, "rmdir");

    // 权限/路径解析
    install_hook_slot(libc_symbol(libc, "chmod"), hooked_chmod, g_chmod, "chmod");
    install_hook_slot(libc_symbol(libc, "fchmod"), hooked_fchmod, g_fchmod, "fchmod");
    install_hook_slot(libc_symbol(libc, "fchmodat"), hooked_fchmodat, g_fchmodat,
                      "fchmodat");
    install_hook_slot(libc_symbol(libc, "realpath"), hooked_realpath, g_realpath,
                      "realpath");

    // 注意：open64/stat64/lstat64 在 arm64 上只是 open/stat/lstat 的别名，
    // 对同一地址重复 Hook 会失败，因此这里不做重复安装。
}

}  // namespace

void init_file_redirect_hooks() {
    InitState expected = InitState::kIdle;
    if (!g_init_state.compare_exchange_strong(expected, InitState::kInstalling,
                                              std::memory_order_acq_rel)) {
        LOGI("file redirect hooks already installing or installed");
        return;
    }

    LOGI("initializing file redirect hooks...");
    install_all_hooks();
    g_init_state.store(InitState::kDone, std::memory_order_release);
    LOGI("file redirect hooks initialization complete");
}

}  // namespace box::io
