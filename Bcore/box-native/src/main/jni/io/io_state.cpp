#include "io/io.h"

// 静态数据成员的唯一类外定义：一个槽对应一个被 hook 的函数。

namespace box {

Hook::Slot Io::g_open;
Hook::Slot Io::g_openat;
Hook::Slot Io::g_open_fortify;
Hook::Slot Io::g_openat_fortify;
Hook::Slot Io::g_fopen;
Hook::Slot Io::g_freopen;
Hook::Slot Io::g_creat;

Hook::Slot Io::g_open64;
Hook::Slot Io::g_openat64;
Hook::Slot Io::g_fopen64;
Hook::Slot Io::g_freopen64;
Hook::Slot Io::g_creat64;

Hook::Slot Io::g_access;
Hook::Slot Io::g_faccessat;
Hook::Slot Io::g_stat;
Hook::Slot Io::g_lstat;
Hook::Slot Io::g_fstatat;
Hook::Slot Io::g_fstat;
Hook::Slot Io::g_fstat64;
Hook::Slot Io::g_stat64;
Hook::Slot Io::g_lstat64;
Hook::Slot Io::g_fstatat64;
Hook::Slot Io::g_statx;
Hook::Slot Io::g_statfs;
Hook::Slot Io::g_statfs64;
Hook::Slot Io::g_statvfs;
Hook::Slot Io::g_statvfs64;
Hook::Slot Io::g_pathconf;

Hook::Slot Io::g_opendir;
Hook::Slot Io::g_scandir;
Hook::Slot Io::g_scandir64;
Hook::Slot Io::g_scandirat;
Hook::Slot Io::g_scandirat64;
Hook::Slot Io::g_getdents64;

Hook::Slot Io::g_link;
Hook::Slot Io::g_linkat;
Hook::Slot Io::g_symlink;
Hook::Slot Io::g_symlinkat;
Hook::Slot Io::g_readlink;
Hook::Slot Io::g_readlinkat;
Hook::Slot Io::g_readlink_chk;
Hook::Slot Io::g_readlinkat_chk;

Hook::Slot Io::g_chown;
Hook::Slot Io::g_lchown;
Hook::Slot Io::g_fchownat;
Hook::Slot Io::g_utime;
Hook::Slot Io::g_utimes;
Hook::Slot Io::g_lutimes;
Hook::Slot Io::g_futimesat;
Hook::Slot Io::g_utimensat;
Hook::Slot Io::g_truncate;
Hook::Slot Io::g_truncate_legacy;

Hook::Slot Io::g_unlink;
Hook::Slot Io::g_unlinkat;
Hook::Slot Io::g_remove;
Hook::Slot Io::g_rename;
Hook::Slot Io::g_renameat;
Hook::Slot Io::g_renameat2;
Hook::Slot Io::g_mkdir;
Hook::Slot Io::g_mkdirat;
Hook::Slot Io::g_rmdir;
Hook::Slot Io::g_mknod;
Hook::Slot Io::g_mknodat;
Hook::Slot Io::g_mkfifo;
Hook::Slot Io::g_mkfifoat;

Hook::Slot Io::g_chmod;
Hook::Slot Io::g_fchmod;
Hook::Slot Io::g_fchmodat;
Hook::Slot Io::g_realpath;

Hook::Slot Io::g_mkstemp;
Hook::Slot Io::g_mkostemp;
Hook::Slot Io::g_mkstemps;
Hook::Slot Io::g_mkostemps;
Hook::Slot Io::g_mkdtemp;
Hook::Slot Io::g_mktemp;
Hook::Slot Io::g_mkstemp64;
Hook::Slot Io::g_mkostemp64;
Hook::Slot Io::g_mkstemps64;
Hook::Slot Io::g_mkostemps64;

Hook::Slot Io::g_mount;
Hook::Slot Io::g_umount;
Hook::Slot Io::g_umount2;
Hook::Slot Io::g_chroot;
Hook::Slot Io::g_acct;
Hook::Slot Io::g_swapon;
Hook::Slot Io::g_swapoff;
Hook::Slot Io::g_quotactl;

Hook::Slot Io::g_chdir;
Hook::Slot Io::g_getcwd;
Hook::Slot Io::g_getcwd_chk;

Hook::Slot Io::g_getxattr;
Hook::Slot Io::g_lgetxattr;
Hook::Slot Io::g_setxattr;
Hook::Slot Io::g_lsetxattr;
Hook::Slot Io::g_listxattr;
Hook::Slot Io::g_llistxattr;
Hook::Slot Io::g_removexattr;
Hook::Slot Io::g_lremovexattr;
Hook::Slot Io::g_inotify_add_watch;

Hook::Slot Io::g_execve;

}  // namespace box
