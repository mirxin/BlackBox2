#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <iterator>
#include <vector>

#include "hook/hook_once.h"
#include "hook/libc/libc_hook.h"
#include "io_hook.h"
#include "io_hooks.h"
#include "io_state.h"
#include "log.h"
#include "path_trace.h"
#include "redirect.h"

namespace box::io {
namespace {

// 安装状态：并发调用时只有一个线程真正安装。
box::hook::InstallOnce g_install_once;

// libc hook 描述表。
//
// “哪个符号换成哪个实现、原始实现放进哪个槽”是 io 的重定向策略，因此留在 io
// 模块；符号解析、同地址去重、补丁空间检查、trampoline 发布交给 hook/libc
// 的安装器，其它模块可以用同一套设施描述自己的表。
const box::hook::libc::HookSpec kPathHooks[] = {
    // ---- 打开/创建 ----
    box::hook::libc::make_hook_spec("open", hooked_open, g_open),
    box::hook::libc::make_hook_spec("openat", hooked_openat, g_openat),
    box::hook::libc::make_hook_spec("__open_2", hooked_open_fortify, g_open_fortify),
    box::hook::libc::make_hook_spec("__openat_2", hooked_openat_fortify,
                                    g_openat_fortify),
    box::hook::libc::make_hook_spec("fopen", hooked_fopen, g_fopen),
    box::hook::libc::make_hook_spec("freopen", hooked_freopen, g_freopen),
    box::hook::libc::make_hook_spec("creat", hooked_creat, g_creat),
    // *64 变体在 arm64 上与基础符号同地址或只是薄封装，复用同一实现；
    // 同地址项由安装器按地址去重跳过。
    box::hook::libc::make_hook_spec("open64", hooked_open, g_open64),
    box::hook::libc::make_hook_spec("openat64", hooked_openat, g_openat64),
    box::hook::libc::make_hook_spec("fopen64", hooked_fopen, g_fopen64),
    box::hook::libc::make_hook_spec("freopen64", hooked_freopen, g_freopen64),
    box::hook::libc::make_hook_spec("creat64", hooked_creat, g_creat64),

    // ---- 状态/访问/文件系统信息 ----
    box::hook::libc::make_hook_spec("access", hooked_access, g_access),
    box::hook::libc::make_hook_spec("faccessat", hooked_faccessat, g_faccessat),
    box::hook::libc::make_hook_spec("stat", hooked_stat, g_stat),
    box::hook::libc::make_hook_spec("lstat", hooked_lstat, g_lstat),
    box::hook::libc::make_hook_spec("fstatat", hooked_fstatat, g_fstatat),
    // fstat 原先不在表里（io 的 stat 家族只覆盖按路径的入口）。crc 把模块的只读
    // open 换成镜像文件后，fstat(fd) 是它最廉价的身份穿透点，必须盖住。
    box::hook::libc::make_hook_spec("fstat", hooked_fstat, g_fstat),
    box::hook::libc::make_hook_spec("fstat64", hooked_fstat, g_fstat64),
    box::hook::libc::make_hook_spec("stat64", hooked_stat, g_stat64),
    box::hook::libc::make_hook_spec("lstat64", hooked_lstat, g_lstat64),
    box::hook::libc::make_hook_spec("fstatat64", hooked_fstatat, g_fstatat64),
    box::hook::libc::make_hook_spec("statx", hooked_statx, g_statx),
    box::hook::libc::make_hook_spec("statfs", hooked_statfs, g_statfs),
    box::hook::libc::make_hook_spec("statfs64", hooked_statfs, g_statfs64),
    box::hook::libc::make_hook_spec("statvfs", hooked_statvfs, g_statvfs),
    box::hook::libc::make_hook_spec("statvfs64", hooked_statvfs, g_statvfs64),
    box::hook::libc::make_hook_spec("pathconf", hooked_pathconf, g_pathconf),

    // ---- 目录枚举 ----
    box::hook::libc::make_hook_spec("opendir", hooked_opendir, g_opendir),
    box::hook::libc::make_hook_spec("scandir", hooked_scandir, g_scandir),
    box::hook::libc::make_hook_spec("scandir64", hooked_scandir, g_scandir64),
    box::hook::libc::make_hook_spec("scandirat", hooked_scandirat, g_scandirat),
    box::hook::libc::make_hook_spec("scandirat64", hooked_scandirat, g_scandirat64),
    // getdents64 是 readdir 的实际后端：opendir/scandir 只能决定“打开哪个目录”，
    // 决定不了“目录里能看到哪些条目”。要隐藏文件只能在这一层做。
    // force_inline：它被 libc 内部的 readdir 直接调用，PLT 腿盖不到（默认配置下
    // 普通符号只走 PLT，见 hook_config.h）。
    box::hook::libc::make_hook_spec("getdents64", hooked_getdents64, g_getdents64, false),

    // ---- 链接 ----
    box::hook::libc::make_hook_spec("link", hooked_link, g_link),
    box::hook::libc::make_hook_spec("linkat", hooked_linkat, g_linkat),
    box::hook::libc::make_hook_spec("symlink", hooked_symlink, g_symlink),
    box::hook::libc::make_hook_spec("symlinkat", hooked_symlinkat, g_symlinkat),
    box::hook::libc::make_hook_spec("readlink", hooked_readlink, g_readlink),
    box::hook::libc::make_hook_spec("readlinkat", hooked_readlinkat, g_readlinkat),
    box::hook::libc::make_hook_spec("__readlink_chk", hooked_readlink_chk,
                                    g_readlink_chk),
    box::hook::libc::make_hook_spec("__readlinkat_chk", hooked_readlinkat_chk,
                                    g_readlinkat_chk),

    // ---- 属主/时间戳/截断 ----
    box::hook::libc::make_hook_spec("chown", hooked_chown, g_chown),
    box::hook::libc::make_hook_spec("lchown", hooked_lchown, g_lchown),
    box::hook::libc::make_hook_spec("fchownat", hooked_fchownat, g_fchownat),
    box::hook::libc::make_hook_spec("utime", hooked_utime, g_utime),
    box::hook::libc::make_hook_spec("utimes", hooked_utimes, g_utimes),
    box::hook::libc::make_hook_spec("lutimes", hooked_lutimes, g_lutimes),
    box::hook::libc::make_hook_spec("utimensat", hooked_utimensat, g_utimensat),
    box::hook::libc::make_hook_spec("futimesat", hooked_futimesat, g_futimesat),
    // bionic 用 __RENAME(truncate64) 让调用者引用 truncate64 符号，
    // 但 truncate 符号仍然存在，两个都覆盖。
    box::hook::libc::make_hook_spec("truncate64", hooked_truncate, g_truncate),
    box::hook::libc::make_hook_spec("truncate", hooked_truncate, g_truncate_legacy),

    // ---- 删除/重命名/目录/特殊文件 ----
    box::hook::libc::make_hook_spec("unlink", hooked_unlink, g_unlink),
    box::hook::libc::make_hook_spec("unlinkat", hooked_unlinkat, g_unlinkat),
    box::hook::libc::make_hook_spec("remove", hooked_remove, g_remove),
    box::hook::libc::make_hook_spec("rename", hooked_rename, g_rename),
    box::hook::libc::make_hook_spec("renameat", hooked_renameat, g_renameat),
    box::hook::libc::make_hook_spec("renameat2", hooked_renameat2, g_renameat2),
    box::hook::libc::make_hook_spec("mkdir", hooked_mkdir, g_mkdir),
    box::hook::libc::make_hook_spec("mkdirat", hooked_mkdirat, g_mkdirat),
    box::hook::libc::make_hook_spec("rmdir", hooked_rmdir, g_rmdir),
    box::hook::libc::make_hook_spec("mknod", hooked_mknod, g_mknod),
    box::hook::libc::make_hook_spec("mknodat", hooked_mknodat, g_mknodat),
    box::hook::libc::make_hook_spec("mkfifo", hooked_mkfifo, g_mkfifo),
    box::hook::libc::make_hook_spec("mkfifoat", hooked_mkfifoat, g_mkfifoat),

    // ---- 权限/路径解析 ----
    box::hook::libc::make_hook_spec("chmod", hooked_chmod, g_chmod),
    box::hook::libc::make_hook_spec("fchmod", hooked_fchmod, g_fchmod),
    box::hook::libc::make_hook_spec("fchmodat", hooked_fchmodat, g_fchmodat),
    box::hook::libc::make_hook_spec("realpath", hooked_realpath, g_realpath),

    // ---- 临时文件模板 ----
    // 模板路径在 libc 内部被反复重试，必须一开始就是虚拟路径。
    box::hook::libc::make_hook_spec("mkstemp", hooked_mkstemp, g_mkstemp),
    box::hook::libc::make_hook_spec("mkostemp", hooked_mkostemp, g_mkostemp),
    box::hook::libc::make_hook_spec("mkstemps", hooked_mkstemps, g_mkstemps),
    box::hook::libc::make_hook_spec("mkostemps", hooked_mkostemps, g_mkostemps),
    box::hook::libc::make_hook_spec("mkdtemp", hooked_mkdtemp, g_mkdtemp),
    box::hook::libc::make_hook_spec("mktemp", hooked_mktemp, g_mktemp),
    box::hook::libc::make_hook_spec("mkstemp64", hooked_mkstemp, g_mkstemp64),
    box::hook::libc::make_hook_spec("mkostemp64", hooked_mkostemp, g_mkostemp64),
    box::hook::libc::make_hook_spec("mkstemps64", hooked_mkstemps, g_mkstemps64),
    box::hook::libc::make_hook_spec("mkostemps64", hooked_mkostemps, g_mkostemps64),

    // ---- 挂载/命名空间/配额 ----
    // 路径直接进内核，中间没有可拦截的 open/stat，只能自己映射。
    box::hook::libc::make_hook_spec("mount", hooked_mount, g_mount),
    box::hook::libc::make_hook_spec("umount", hooked_umount, g_umount),
    box::hook::libc::make_hook_spec("umount2", hooked_umount2, g_umount2),
    box::hook::libc::make_hook_spec("chroot", hooked_chroot, g_chroot),
    box::hook::libc::make_hook_spec("acct", hooked_acct, g_acct),
    box::hook::libc::make_hook_spec("swapon", hooked_swapon, g_swapon),
    box::hook::libc::make_hook_spec("swapoff", hooked_swapoff, g_swapoff),
    box::hook::libc::make_hook_spec("quotactl", hooked_quotactl, g_quotactl),

    // ---- 工作目录 ----
    // 相对路径由内核基于 cwd 解析，cwd 不虚拟化就会绕过全部路径重定向。
    box::hook::libc::make_hook_spec("chdir", hooked_chdir, g_chdir),
    box::hook::libc::make_hook_spec("getcwd", hooked_getcwd, g_getcwd),
    box::hook::libc::make_hook_spec("__getcwd_chk", hooked_getcwd_chk, g_getcwd_chk),

    // ---- 扩展属性/监听 ----
    box::hook::libc::make_hook_spec("getxattr", hooked_getxattr, g_getxattr),
    box::hook::libc::make_hook_spec("lgetxattr", hooked_lgetxattr, g_lgetxattr),
    box::hook::libc::make_hook_spec("setxattr", hooked_setxattr, g_setxattr),
    box::hook::libc::make_hook_spec("lsetxattr", hooked_lsetxattr, g_lsetxattr),
    box::hook::libc::make_hook_spec("listxattr", hooked_listxattr, g_listxattr),
    box::hook::libc::make_hook_spec("llistxattr", hooked_llistxattr, g_llistxattr),
    box::hook::libc::make_hook_spec("removexattr", hooked_removexattr,
                                    g_removexattr),
    box::hook::libc::make_hook_spec("lremovexattr", hooked_lremovexattr,
                                    g_lremovexattr),
    box::hook::libc::make_hook_spec("inotify_add_watch", hooked_inotify_add_watch,
                                    g_inotify_add_watch),

    // ---- 进程加载 ----
    // execve 是路径交给内核加载可执行文件的最后一步，内核不认识虚拟根；
    // bionic 的 execv/execvp/execvpe/execl*/fexecl* 以及 posix_spawn 都汇聚到它。
    //
    // force_inline：本表里与 getdents64 并列的两个强制项之一。它必须进程级生效 ——
    // 除了访客 so 自己的调用，bionic 的 system()/popen() 是在 libc 内部直接调到
    // 这里来的（不经过任何调用者的 GOT 槽），漏掉它会让访客通过 shell 启动的
    // 子进程看到未翻译的虚拟路径。其余符号只走 PLT（见 hook_config.h）。
    box::hook::libc::make_hook_spec("execve", hooked_execve, g_execve,
                                    /*force_inline=*/false),
};

// 排查用：BOX_IO_HOOKS_OFF=open,stat,execve 可以跳过指定符号，
// 不重编就能二分出是哪个 hook 引起的崩溃。
bool symbol_disabled(const char *symbol, const char *list) {
    if (symbol == nullptr || list == nullptr) {
        return false;
    }
    const size_t symbol_length = strlen(symbol);
    for (const char *cursor = list; *cursor != '\0';) {
        while (*cursor == ',' || *cursor == ' ' || *cursor == '\t') {
            ++cursor;
        }
        const char *end = cursor;
        while (*end != '\0' && *end != ',' && *end != ' ' && *end != '\t') {
            ++end;
        }
        const size_t length = static_cast<size_t>(end - cursor);
        if (length == symbol_length && strncmp(cursor, symbol, length) == 0) {
            return true;
        }
        cursor = end;
    }
    return false;
}

void install_all_hooks() {
    box::hook::libc::Installer installer("libc.so");
    if (!installer.valid()) {
        return;
    }

    const char *disabled = getenv("BOX_IO_HOOKS_OFF");
    if (disabled == nullptr || disabled[0] == '\0') {
        const size_t installed = installer.install(kPathHooks, std::size(kPathHooks));
        LOGI("installed %zu path hooks", installed);
        return;
    }

    std::vector<box::hook::libc::HookSpec> kept;
    kept.reserve(std::size(kPathHooks));
    for (const box::hook::libc::HookSpec &spec : kPathHooks) {
        if (!symbol_disabled(spec.symbol, disabled)) {
            kept.push_back(spec);
        }
    }
    const size_t installed = installer.install(kept.data(), kept.size());
    LOGI("installed %zu path hooks (%zu skipped by BOX_IO_HOOKS_OFF)",
         installed, std::size(kPathHooks) - kept.size());
}

}  // namespace

void init_file_redirect_hooks() {
    if (!g_install_once.begin()) {
        LOGI("file redirect hooks already installing or installed");
        return;
    }

    LOGI("initializing file redirect hooks...");
    // execve hook 依赖的外部信息（shim 路径、继承的 syscall 开关、快照）先准备
    // 好，之后 hook 本体只读这些常量，避免在 vfork 子进程里做危险操作。
    prepare_exec_hook();
    install_all_hooks();
    g_install_once.finish();
    LOGI("file redirect hooks initialization complete");
}

void preload_init() {
    // 访客进程的重定向配置通过环境变量下发；宿主进程没有这些变量，
    // 配置由 JNI set* 接口另行写入。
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

    // 排查用：设了 BOX_IO_PATH_TRACE 才记录映射轨迹，正常运行时为零开销。
    const char *path_trace = getenv("BOX_IO_PATH_TRACE");
    if (path_trace != nullptr && path_trace[0] != '\0' && path_trace[0] != '0') {
        set_path_trace_enabled(true);
    }

    LOGI("io preload: installing path hooks in pid %d (uid=%s)", getpid(),
         user_id != nullptr ? user_id : "?");
    init_file_redirect_hooks();
}

}  // namespace box::io
