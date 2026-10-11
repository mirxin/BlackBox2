#include <dlfcn.h>
#include <stdlib.h>
#include <unistd.h>

#include <atomic>
#include <vector>

#include "hook_slot.h"
#include "io_hook.h"
#include "io_hooks.h"
#include "io_state.h"
#include "log.h"
#include "redirect.h"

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

// 一次性安装器：负责符号解析、同一地址去重、逐个发布 HookSlot。
//
// 去重原因：arm64 上 stat64/lstat64/fstatat64、creat64、freopen64、scandir64 等
// 可能与基础符号指向同一地址，对同一地址重复 DobbyHook 会失败。
struct Installer {
    void *libc = nullptr;
    std::vector<void *> seen;
    size_t installed = 0;

    template <typename Fn, typename HookedFn>
    void hook(const char *name, HookedFn hooked, HookSlot<Fn> &slot) {
        void *target = libc_symbol(libc, name);
        if (target != nullptr) {
            for (const void *address : seen) {
                if (address == target) {
                    // LOGI("skip %s: shares address with an already handled hook", name);
                    return;
                }
            }
            // 无论安装成功与否都记录地址，避免同一地址的别名（stat64/creat64/...）
            // 被重复尝试。
            seen.push_back(target);
        }
        if (install_hook_slot(target, hooked, slot, name)) {
            ++installed;
        }
    }
};

void install_all_hooks() {
    void *libc = dlopen("libc.so", RTLD_NOW | RTLD_LOCAL);
    if (libc == nullptr) {
        LOGE("dlopen libc.so failed: %s", dlerror());
        return;
    }

    Installer installer;
    installer.libc = libc;

    // ---- 打开/创建 ----
    installer.hook("open", hooked_open, g_open);
    installer.hook("openat", hooked_openat, g_openat);
    installer.hook("fopen", hooked_fopen, g_fopen);
    installer.hook("freopen", hooked_freopen, g_freopen);
    installer.hook("creat", hooked_creat, g_creat);
    // *64 变体复用基础 Hook 实现（LP64 结构布局一致），按地址去重的逻辑会
    // 自动跳过与基础符号同地址的项。
    installer.hook("open64", hooked_open, g_open64);
    installer.hook("openat64", hooked_openat, g_openat64);
    installer.hook("fopen64", hooked_fopen, g_fopen64);
    installer.hook("freopen64", hooked_freopen, g_freopen64);
    installer.hook("creat64", hooked_creat, g_creat64);
    // FORTIFY 运行时检查版本，很多 .so 实际调用的是这两个符号。
    installer.hook("__open_2", hooked_open2, g_open2);
    installer.hook("__openat_2", hooked_openat2, g_openat2);

    // ---- 状态/访问/文件系统信息 ----
    installer.hook("access", hooked_access, g_access);
    installer.hook("faccessat", hooked_faccessat, g_faccessat);
    installer.hook("stat", hooked_stat, g_stat);
    installer.hook("lstat", hooked_lstat, g_lstat);
    installer.hook("fstatat", hooked_fstatat, g_fstatat);
    installer.hook("stat64", hooked_stat, g_stat64);
    installer.hook("lstat64", hooked_lstat, g_lstat64);
    installer.hook("fstatat64", hooked_fstatat, g_fstatat64);
    installer.hook("statx", hooked_statx, g_statx);
    installer.hook("statfs", hooked_statfs, g_statfs);
    installer.hook("statfs64", hooked_statfs, g_statfs64);
    installer.hook("statvfs", hooked_statvfs, g_statvfs);
    installer.hook("statvfs64", hooked_statvfs, g_statvfs64);
    installer.hook("pathconf", hooked_pathconf, g_pathconf);

    // ---- 目录枚举 ----
    installer.hook("opendir", hooked_opendir, g_opendir);
    installer.hook("scandir", hooked_scandir, g_scandir);
    installer.hook("scandir64", hooked_scandir, g_scandir64);
    installer.hook("scandirat", hooked_scandirat, g_scandirat);
    installer.hook("scandirat64", hooked_scandirat, g_scandirat64);

    // ---- 链接 ----
    installer.hook("link", hooked_link, g_link);
    installer.hook("linkat", hooked_linkat, g_linkat);
    installer.hook("symlink", hooked_symlink, g_symlink);
    installer.hook("symlinkat", hooked_symlinkat, g_symlinkat);
    installer.hook("readlink", hooked_readlink, g_readlink);
    installer.hook("readlinkat", hooked_readlinkat, g_readlinkat);
    installer.hook("__readlink_chk", hooked_readlink_chk, g_readlink_chk);
    installer.hook("__readlinkat_chk", hooked_readlinkat_chk, g_readlinkat_chk);

    // ---- 属主/时间戳/截断 ----
    installer.hook("chown", hooked_chown, g_chown);
    installer.hook("lchown", hooked_lchown, g_lchown);
    installer.hook("fchownat", hooked_fchownat, g_fchownat);
    installer.hook("utime", hooked_utime, g_utime);
    installer.hook("utimes", hooked_utimes, g_utimes);
    installer.hook("lutimes", hooked_lutimes, g_lutimes);
    installer.hook("utimensat", hooked_utimensat, g_utimensat);
    installer.hook("futimesat", hooked_futimesat, g_futimesat);
    // bionic 用 __RENAME(truncate64)，调用者引用的是 truncate64 符号；
    // truncate 符号仍可能存在，一并覆盖。
    installer.hook("truncate64", hooked_truncate, g_truncate);
    installer.hook("truncate", hooked_truncate, g_truncate_compat);

    // ---- 删除/重命名/目录/特殊文件 ----
    installer.hook("unlink", hooked_unlink, g_unlink);
    installer.hook("unlinkat", hooked_unlinkat, g_unlinkat);
    installer.hook("remove", hooked_remove, g_remove);
    installer.hook("rename", hooked_rename, g_rename);
    installer.hook("renameat", hooked_renameat, g_renameat);
    installer.hook("renameat2", hooked_renameat2, g_renameat2);
    installer.hook("mkdir", hooked_mkdir, g_mkdir);
    installer.hook("mkdirat", hooked_mkdirat, g_mkdirat);
    installer.hook("rmdir", hooked_rmdir, g_rmdir);
    installer.hook("mknod", hooked_mknod, g_mknod);
    installer.hook("mknodat", hooked_mknodat, g_mknodat);
    installer.hook("mkfifo", hooked_mkfifo, g_mkfifo);
    installer.hook("mkfifoat", hooked_mkfifoat, g_mkfifoat);

    // ---- 权限/路径解析 ----
    installer.hook("chmod", hooked_chmod, g_chmod);
    installer.hook("fchmod", hooked_fchmod, g_fchmod);
    installer.hook("fchmodat", hooked_fchmodat, g_fchmodat);
    installer.hook("realpath", hooked_realpath, g_realpath);

    // ---- 工作目录 ----
    // 相对路径由内核基于 cwd 解析，cwd 不虚拟化就会绕过全部路径重定向。
    installer.hook("chdir", hooked_chdir, g_chdir);
    installer.hook("getcwd", hooked_getcwd, g_getcwd);
    installer.hook("__getcwd_chk", hooked_getcwd_chk, g_getcwd_chk);

    // ---- 进程加载 ----
    // execve 是路径交给内核加载可执行文件的最后一步，内核不认识虚拟根；
    // 且 bionic 的 execv/execvp/execvpe/execl*/fexecve、posix_spawn 都汇聚到它。
    installer.hook("execve", hooked_execve, g_execve);

    // ---- 扩展属性/监听 ----
    installer.hook("getxattr", hooked_getxattr, g_getxattr);
    installer.hook("lgetxattr", hooked_lgetxattr, g_lgetxattr);
    installer.hook("setxattr", hooked_setxattr, g_setxattr);
    installer.hook("lsetxattr", hooked_lsetxattr, g_lsetxattr);
    installer.hook("listxattr", hooked_listxattr, g_listxattr);
    installer.hook("llistxattr", hooked_llistxattr, g_llistxattr);
    installer.hook("removexattr", hooked_removexattr, g_removexattr);
    installer.hook("lremovexattr", hooked_lremovexattr, g_lremovexattr);
    installer.hook("inotify_add_watch", hooked_inotify_add_watch, g_inotify_add_watch);

    LOGI("installed %zu path hooks", installer.installed);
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

void preload_init() {
    // 访客进程的重定向配置通过环境变量下发（见 io/hooks_exec.cpp）。
    // 宿主进程没有这些变量，配置由 JNI set* 接口另行写入。
    const char *internal = getenv("BOX_IO_INTERNAL_PREFIX");
    const char *external = getenv("BOX_IO_EXTERNAL_PREFIX");
    const char *user_id = getenv("BOX_IO_USER_ID");
    const char *host_package = getenv("BOX_IO_HOST_PACKAGE");

    if (internal != nullptr) {
        set_internal_directory_prefix(internal);
    }
    if (external != nullptr) {
        set_external_directory_prefix(external);
    }
    if (user_id != nullptr) {
        set_redirect_user_id(atoi(user_id));
    }
    if (host_package != nullptr) {
        set_host_package_name(host_package);
    }

    LOGI("io preload: installing path hooks in pid %d (uid=%s)",
         getpid(), user_id != nullptr ? user_id : "?");
    init_file_redirect_hooks();
}

}  // namespace box::io
