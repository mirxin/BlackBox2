#include "io/io.h"

#include <iterator>

namespace box {
namespace {

Hook::Once g_install_once;

// 这里只管「谁换成谁、原始实现放哪个槽」；符号解析、同址去重、补丁空间检查、trampoline 发布都在 hook/libc。
const Hook::Spec kPathHooks[] = {
    Hook::make_spec("open", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_open), Io::g_open),
    Hook::make_spec("openat", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_openat),
                    Io::g_openat),
    Hook::make_spec("__open_2", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_open_fortify),
                    Io::g_open_fortify),
    Hook::make_spec("__openat_2", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_openat_fortify),
                    Io::g_openat_fortify),
    Hook::make_spec("fopen", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_fopen),
                    Io::g_fopen),
    Hook::make_spec("freopen", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_freopen),
                    Io::g_freopen),
    Hook::make_spec("creat", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_creat),
                    Io::g_creat),
    Hook::make_spec("open64", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_open),
                    Io::g_open64),
    Hook::make_spec("openat64", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_openat),
                    Io::g_openat64),
    Hook::make_spec("fopen64", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_fopen),
                    Io::g_fopen64),
    Hook::make_spec("freopen64", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_freopen),
                    Io::g_freopen64),
    Hook::make_spec("creat64", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_creat),
                    Io::g_creat64),

    Hook::make_spec("access", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_access),
                    Io::g_access),
    Hook::make_spec("faccessat", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_faccessat),
                    Io::g_faccessat),
    Hook::make_spec("stat", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_stat), Io::g_stat),
    Hook::make_spec("lstat", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_lstat),
                    Io::g_lstat),
    Hook::make_spec("fstatat", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_fstatat),
                    Io::g_fstatat),
    Hook::make_spec("fstat", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_fstat),
                    Io::g_fstat),
    Hook::make_spec("fstat64", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_fstat),
                    Io::g_fstat64),
    Hook::make_spec("stat64", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_stat),
                    Io::g_stat64),
    Hook::make_spec("lstat64", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_lstat),
                    Io::g_lstat64),
    Hook::make_spec("fstatat64", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_fstatat),
                    Io::g_fstatat64),
    Hook::make_spec("statx", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_statx),
                    Io::g_statx),
    Hook::make_spec("statfs", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_statfs),
                    Io::g_statfs),
    Hook::make_spec("statfs64", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_statfs),
                    Io::g_statfs64),
    Hook::make_spec("statvfs", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_statvfs),
                    Io::g_statvfs),
    Hook::make_spec("statvfs64", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_statvfs),
                    Io::g_statvfs64),
    Hook::make_spec("pathconf", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_pathconf),
                    Io::g_pathconf),

    Hook::make_spec("opendir", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_opendir),
                    Io::g_opendir),
    Hook::make_spec("scandir", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_scandir),
                    Io::g_scandir),
    Hook::make_spec("scandir64", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_scandir),
                    Io::g_scandir64),
    Hook::make_spec("scandirat", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_scandirat),
                    Io::g_scandirat),
    Hook::make_spec("scandirat64", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_scandirat),
                    Io::g_scandirat64),
    // 隐藏条目只能在 getdents64 这层：opendir/scandir 只决定打开哪个目录。
    Hook::make_spec("getdents64", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_getdents64),
                    Io::g_getdents64),

    Hook::make_spec("link", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_link), Io::g_link),
    Hook::make_spec("linkat", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_linkat),
                    Io::g_linkat),
    Hook::make_spec("symlink", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_symlink),
                    Io::g_symlink),
    Hook::make_spec("symlinkat", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_symlinkat),
                    Io::g_symlinkat),
    Hook::make_spec("readlink", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_readlink),
                    Io::g_readlink),
    Hook::make_spec("readlinkat", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_readlinkat),
                    Io::g_readlinkat),
    Hook::make_spec("__readlink_chk", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_readlink_chk),
                    Io::g_readlink_chk),
    Hook::make_spec("__readlinkat_chk",
                    reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_readlinkat_chk),
                    Io::g_readlinkat_chk),

    Hook::make_spec("chown", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_chown),
                    Io::g_chown),
    Hook::make_spec("lchown", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_lchown),
                    Io::g_lchown),
    Hook::make_spec("fchownat", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_fchownat),
                    Io::g_fchownat),
    Hook::make_spec("utime", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_utime),
                    Io::g_utime),
    Hook::make_spec("utimes", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_utimes),
                    Io::g_utimes),
    Hook::make_spec("lutimes", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_lutimes),
                    Io::g_lutimes),
    Hook::make_spec("utimensat", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_utimensat),
                    Io::g_utimensat),
    Hook::make_spec("futimesat", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_futimesat),
                    Io::g_futimesat),
    // bionic 用 __RENAME 让调用者引用 truncate64，但 truncate 符号仍在：两个都覆盖。
    Hook::make_spec("truncate64", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_truncate),
                    Io::g_truncate),
    Hook::make_spec("truncate", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_truncate),
                    Io::g_truncate_legacy),

    Hook::make_spec("unlink", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_unlink),
                    Io::g_unlink),
    Hook::make_spec("unlinkat", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_unlinkat),
                    Io::g_unlinkat),
    Hook::make_spec("remove", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_remove),
                    Io::g_remove),
    Hook::make_spec("rename", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_rename),
                    Io::g_rename),
    Hook::make_spec("renameat", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_renameat),
                    Io::g_renameat),
    Hook::make_spec("renameat2", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_renameat2),
                    Io::g_renameat2),
    Hook::make_spec("mkdir", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_mkdir),
                    Io::g_mkdir),
    Hook::make_spec("mkdirat", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_mkdirat),
                    Io::g_mkdirat),
    Hook::make_spec("rmdir", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_rmdir),
                    Io::g_rmdir),
    Hook::make_spec("mknod", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_mknod),
                    Io::g_mknod),
    Hook::make_spec("mknodat", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_mknodat),
                    Io::g_mknodat),
    Hook::make_spec("mkfifo", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_mkfifo),
                    Io::g_mkfifo),
    Hook::make_spec("mkfifoat", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_mkfifoat),
                    Io::g_mkfifoat),

    Hook::make_spec("chmod", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_chmod),
                    Io::g_chmod),
    Hook::make_spec("fchmod", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_fchmod),
                    Io::g_fchmod),
    Hook::make_spec("fchmodat", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_fchmodat),
                    Io::g_fchmodat),
    Hook::make_spec("realpath", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_realpath),
                    Io::g_realpath),

    // 模板在 libc 内部被反复重试：必须一开始就是虚拟路径。
    Hook::make_spec("mkstemp", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_mkstemp),
                    Io::g_mkstemp),
    Hook::make_spec("mkostemp", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_mkostemp),
                    Io::g_mkostemp),
    Hook::make_spec("mkstemps", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_mkstemps),
                    Io::g_mkstemps),
    Hook::make_spec("mkostemps", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_mkostemps),
                    Io::g_mkostemps),
    Hook::make_spec("mkdtemp", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_mkdtemp),
                    Io::g_mkdtemp),
    Hook::make_spec("mktemp", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_mktemp),
                    Io::g_mktemp),
    Hook::make_spec("mkstemp64", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_mkstemp),
                    Io::g_mkstemp64),
    Hook::make_spec("mkostemp64", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_mkostemp),
                    Io::g_mkostemp64),
    Hook::make_spec("mkstemps64", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_mkstemps),
                    Io::g_mkstemps64),
    Hook::make_spec("mkostemps64", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_mkostemps),
                    Io::g_mkostemps64),

    Hook::make_spec("mount", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_mount),
                    Io::g_mount),
    Hook::make_spec("umount", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_umount),
                    Io::g_umount),
    Hook::make_spec("umount2", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_umount2),
                    Io::g_umount2),
    Hook::make_spec("chroot", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_chroot),
                    Io::g_chroot),
    Hook::make_spec("acct", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_acct), Io::g_acct),
    Hook::make_spec("swapon", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_swapon),
                    Io::g_swapon),
    Hook::make_spec("swapoff", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_swapoff),
                    Io::g_swapoff),
    Hook::make_spec("quotactl", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_quotactl),
                    Io::g_quotactl),

    // 相对路径由内核按 cwd 解析：cwd 不虚拟化就会绕过全部重定向。
    Hook::make_spec("chdir", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_chdir),
                    Io::g_chdir),
    Hook::make_spec("getcwd", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_getcwd),
                    Io::g_getcwd),
    Hook::make_spec("__getcwd_chk", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_getcwd_chk),
                    Io::g_getcwd_chk),

    Hook::make_spec("getxattr", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_getxattr),
                    Io::g_getxattr),
    Hook::make_spec("lgetxattr", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_lgetxattr),
                    Io::g_lgetxattr),
    Hook::make_spec("setxattr", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_setxattr),
                    Io::g_setxattr),
    Hook::make_spec("lsetxattr", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_lsetxattr),
                    Io::g_lsetxattr),
    Hook::make_spec("listxattr", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_listxattr),
                    Io::g_listxattr),
    Hook::make_spec("llistxattr", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_llistxattr),
                    Io::g_llistxattr),
    Hook::make_spec("removexattr", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_removexattr),
                    Io::g_removexattr),
    Hook::make_spec("lremovexattr", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_lremovexattr),
                    Io::g_lremovexattr),
    Hook::make_spec("inotify_add_watch",
                    reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_inotify_add_watch),
                    Io::g_inotify_add_watch),

    Hook::make_spec("execve", reinterpret_cast<dobby_dummy_func_t>(&Io::hooked_execve),
                    Io::g_execve),
};

void install_all_hooks() {
    Hook::Installer installer("libc.so");
    if (!installer.valid()) {
        return;
    }
    installer.install(kPathHooks, std::size(kPathHooks));
}

}  // namespace

void Io::init_file_redirect_hooks() {
    if (!g_install_once.begin()) {
        return;
    }
    // 先备好 shim 路径与快照：hook 本体只读这些常量，不在 vfork 子进程里分配。
    prepare_exec_hook();
    install_all_hooks();
    g_install_once.finish();
}

void Io::preload_init() {
    // 配置不读环境变量：link（priority=0）已按 vpid 取回 clientconfig 写入快照。
    init_file_redirect_hooks();
}

}  // namespace box
