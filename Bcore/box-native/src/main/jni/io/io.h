#ifndef BOX_IO_IO_H
#define BOX_IO_IO_H

#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/vfs.h>
#include <time.h>
#include <utime.h>

#include <string>

#include "hook/hook.h"

namespace box {

// io 层：guest 路径重定向、视图修正、以及对 libc 路径/元数据函数的整套 hook。
//
// 每个被 hook 的函数一个槽（Hook::Slot）：未发布时取到 nullptr，调用方走裸 syscall
// 降级 —— 这些函数正被 inline hook，trampoline 没就位时调同名函数会重入。
class Io {
public:
    // 被 hook 的 libc 函数原型。libc.map.txt 里标 `# arm x86` 的符号（__open/__openat/__getcwd）在 arm64 不导出。
    using OpenFunc = int (*)(const char *, int, ...);
    using OpenAtFunc = int (*)(int, const char *, int, ...);
    using OpenFortifyFunc = int (*)(const char *, int);
    using OpenAtFortifyFunc = int (*)(int, const char *, int);
    using FopenFunc = FILE *(*)(const char *, const char *);
    using FreopenFunc = FILE *(*)(const char *, const char *, FILE *);
    using CreatFunc = int (*)(const char *, mode_t);

    using AccessFunc = int (*)(const char *, int);
    using FaccessatFunc = int (*)(int, const char *, int, int);
    using StatFunc = int (*)(const char *, struct stat *);
    using LstatFunc = int (*)(const char *, struct stat *);
    using FstatatFunc = int (*)(int, const char *, struct stat *, int);
    using FstatFunc = int (*)(int, struct stat *);
    using StatxFunc = int (*)(int, const char *, int, unsigned int, struct statx *);
    using StatfsFunc = int (*)(const char *, struct statfs *);
    using StatvfsFunc = int (*)(const char *, struct statvfs *);
    using PathconfFunc = long (*)(const char *, int);

    using OpendirFunc = DIR *(*)(const char *);
    using ScandirFunc = int (*)(const char *, struct dirent ***,
                                int (*)(const struct dirent *),
                                int (*)(const struct dirent **, const struct dirent **));
    using ScandiratFunc = int (*)(int, const char *, struct dirent ***,
                                  int (*)(const struct dirent *),
                                  int (*)(const struct dirent **, const struct dirent **));
    using Getdents64Func = ssize_t (*)(int, void *, size_t);

    using LinkFunc = int (*)(const char *, const char *);
    using LinkatFunc = int (*)(int, const char *, int, const char *, int);
    using SymlinkFunc = int (*)(const char *, const char *);
    using SymlinkatFunc = int (*)(const char *, int, const char *);
    using ReadlinkFunc = ssize_t (*)(const char *, char *, size_t);
    using ReadlinkatFunc = ssize_t (*)(int, const char *, char *, size_t);
    using ReadlinkChkFunc = ssize_t (*)(const char *, char *, size_t, size_t);
    using ReadlinkatChkFunc = ssize_t (*)(int, const char *, char *, size_t, size_t);

    using ChownFunc = int (*)(const char *, uid_t, gid_t);
    using LchownFunc = int (*)(const char *, uid_t, gid_t);
    using FchownatFunc = int (*)(int, const char *, uid_t, gid_t, int);
    using UtimeFunc = int (*)(const char *, const struct utimbuf *);
    using UtimesFunc = int (*)(const char *, const struct timeval[2]);
    using LutimesFunc = int (*)(const char *, const struct timeval[2]);
    using FutimesatFunc = int (*)(int, const char *, const struct timeval[2]);
    using UtimensatFunc = int (*)(int, const char *, const struct timespec[2], int);
    using TruncateFunc = int (*)(const char *, off64_t);

    using UnlinkFunc = int (*)(const char *);
    using UnlinkatFunc = int (*)(int, const char *, int);
    using RemoveFunc = int (*)(const char *);
    using RenameFunc = int (*)(const char *, const char *);
    using RenameatFunc = int (*)(int, const char *, int, const char *);
    using Renameat2Func = int (*)(int, const char *, int, const char *, unsigned int);
    using MkdirFunc = int (*)(const char *, mode_t);
    using MkdiratFunc = int (*)(int, const char *, mode_t);
    using RmdirFunc = int (*)(const char *);
    using MknodFunc = int (*)(const char *, mode_t, dev_t);
    using MknodatFunc = int (*)(int, const char *, mode_t, dev_t);
    using MkfifoFunc = int (*)(const char *, mode_t);
    using MkfifoatFunc = int (*)(int, const char *, mode_t);

    using ChmodFunc = int (*)(const char *, mode_t);
    using FchmodFunc = int (*)(int, mode_t);
    using FchmodatFunc = int (*)(int, const char *, mode_t, int);
    using RealpathFunc = char *(*)(const char *, char *);

    using MkstempFunc = int (*)(char *);
    using MkostempFunc = int (*)(char *, int);
    using MkstempsFunc = int (*)(char *, int);
    using MkostempsFunc = int (*)(char *, int, int);
    using MkdtempFunc = char *(*)(char *);
    using MktempFunc = char *(*)(char *);

    using MountFunc = int (*)(const char *, const char *, const char *, unsigned long,
                              const void *);
    using UmountFunc = int (*)(const char *);
    using Umount2Func = int (*)(const char *, int);
    using ChrootFunc = int (*)(const char *);
    using AcctFunc = int (*)(const char *);
    using SwaponFunc = int (*)(const char *, int);
    using SwapoffFunc = int (*)(const char *);
    using QuotactlFunc = int (*)(int, const char *, int, char *);

    using GetxattrFunc = ssize_t (*)(const char *, const char *, void *, size_t);
    using SetxattrFunc = ssize_t (*)(const char *, const char *, const void *, size_t, int);
    using ListxattrFunc = ssize_t (*)(const char *, char *, size_t);
    using RemovexattrFunc = int (*)(const char *, const char *);
    using InotifyAddWatchFunc = int (*)(int, const char *, uint32_t);

    // 被 hook 函数的槽：每个符号一个，安装时由 hook 层写入 trampoline。
    static Hook::Slot g_open;
    static Hook::Slot g_openat;
    static Hook::Slot g_open_fortify;
    static Hook::Slot g_openat_fortify;
    static Hook::Slot g_fopen;
    static Hook::Slot g_freopen;
    static Hook::Slot g_creat;

    static Hook::Slot g_open64;
    static Hook::Slot g_openat64;
    static Hook::Slot g_fopen64;
    static Hook::Slot g_freopen64;
    static Hook::Slot g_creat64;

    static Hook::Slot g_access;
    static Hook::Slot g_faccessat;
    static Hook::Slot g_stat;
    static Hook::Slot g_lstat;
    static Hook::Slot g_fstatat;
    static Hook::Slot g_fstat;
    static Hook::Slot g_fstat64;
    static Hook::Slot g_stat64;
    static Hook::Slot g_lstat64;
    static Hook::Slot g_fstatat64;
    static Hook::Slot g_statx;
    static Hook::Slot g_statfs;
    static Hook::Slot g_statfs64;
    static Hook::Slot g_statvfs;
    static Hook::Slot g_statvfs64;
    static Hook::Slot g_pathconf;

    static Hook::Slot g_opendir;
    static Hook::Slot g_scandir;
    static Hook::Slot g_scandir64;
    static Hook::Slot g_scandirat;
    static Hook::Slot g_scandirat64;
    static Hook::Slot g_getdents64;

    static Hook::Slot g_link;
    static Hook::Slot g_linkat;
    static Hook::Slot g_symlink;
    static Hook::Slot g_symlinkat;
    static Hook::Slot g_readlink;
    static Hook::Slot g_readlinkat;
    static Hook::Slot g_readlink_chk;
    static Hook::Slot g_readlinkat_chk;

    static Hook::Slot g_chown;
    static Hook::Slot g_lchown;
    static Hook::Slot g_fchownat;
    static Hook::Slot g_utime;
    static Hook::Slot g_utimes;
    static Hook::Slot g_lutimes;
    static Hook::Slot g_futimesat;
    static Hook::Slot g_utimensat;
    static Hook::Slot g_truncate;
    static Hook::Slot g_truncate_legacy;

    static Hook::Slot g_unlink;
    static Hook::Slot g_unlinkat;
    static Hook::Slot g_remove;
    static Hook::Slot g_rename;
    static Hook::Slot g_renameat;
    static Hook::Slot g_renameat2;
    static Hook::Slot g_mkdir;
    static Hook::Slot g_mkdirat;
    static Hook::Slot g_rmdir;
    static Hook::Slot g_mknod;
    static Hook::Slot g_mknodat;
    static Hook::Slot g_mkfifo;
    static Hook::Slot g_mkfifoat;

    static Hook::Slot g_chmod;
    static Hook::Slot g_fchmod;
    static Hook::Slot g_fchmodat;
    static Hook::Slot g_realpath;

    static Hook::Slot g_mkstemp;
    static Hook::Slot g_mkostemp;
    static Hook::Slot g_mkstemps;
    static Hook::Slot g_mkostemps;
    static Hook::Slot g_mkdtemp;
    static Hook::Slot g_mktemp;
    static Hook::Slot g_mkstemp64;
    static Hook::Slot g_mkostemp64;
    static Hook::Slot g_mkstemps64;
    static Hook::Slot g_mkostemps64;

    static Hook::Slot g_mount;
    static Hook::Slot g_umount;
    static Hook::Slot g_umount2;
    static Hook::Slot g_chroot;
    static Hook::Slot g_acct;
    static Hook::Slot g_swapon;
    static Hook::Slot g_swapoff;
    static Hook::Slot g_quotactl;

    static Hook::Slot g_chdir;
    static Hook::Slot g_getcwd;
    static Hook::Slot g_getcwd_chk;

    static Hook::Slot g_getxattr;
    static Hook::Slot g_lgetxattr;
    static Hook::Slot g_setxattr;
    static Hook::Slot g_lsetxattr;
    static Hook::Slot g_listxattr;
    static Hook::Slot g_llistxattr;
    static Hook::Slot g_removexattr;
    static Hook::Slot g_lremovexattr;
    static Hook::Slot g_inotify_add_watch;

    static Hook::Slot g_execve;

    static void set_redirect_user_id(int user_id);
    static void set_internal_directory_prefix(const char *prefix);
    static void set_external_directory_prefix(const char *prefix);
    static void set_host_package_name(const char *package);
    // 本进程虚拟号（来自 link 的 clientconfig），execve 时写进子进程的 BOX_VPID。
    static void set_vpid(int vpid);

    struct RedirectSnapshot {
        int user_id;
        int vpid;
        char internal_prefix[PATH_MAX];
        char external_prefix[PATH_MAX];
        char host_package[256];
    };

    static const RedirectSnapshot *redirect_snapshot();
    static void refresh_redirect_snapshot();

    // 命中写 storage 并返回其内容。会 malloc，**不能在 vfork 子进程里用**。
    static const char *apply_redirect(const char *path, std::string &storage);

    // vfork 安全：线程局部槽池，零分配零加锁；槽位只 8 个且会被覆盖，跨深层调用长期保存须用 std::string 版。
    static const char *apply_redirect_buf(const char *path);

    struct AtPathView {
        int dirfd = AT_FDCWD;
        const char *original = nullptr;
        const char *mapped = nullptr;

        const char *path() const { return mapped != nullptr ? mapped : original; }
    };

    static AtPathView redirect_at_path_buf(int dirfd, const char *pathname);

    static const char *apply_redirect_into(const char *path, char *out, size_t out_size);
    static const char *reverse_redirect_into(const char *path, char *out, size_t out_size);
    static bool is_virtual_path(const char *path);

    // guest → 真实路径映射（纯函数）。与 PathRedirect.java 一一对应，必须同步修改。
    static bool map_guest_path(const char *absolute_path, const RedirectSnapshot &config,
                               char *out, size_t out_size);

    static bool path_is_virtual_under(const char *path, const RedirectSnapshot &config);

    static const char *reverse_map_path(const char *path, const RedirectSnapshot &config,
                                        char *out, size_t out_size);

    // dirfd + 相对路径 → guest 视角绝对路径。全程只用裸 syscall 与反向重定向，不重入 libc。
    static bool resolve_at_path_into(int dirfd, const char *pathname, char *out, size_t out_size);

    static mode_t take_open_mode(int flags, va_list args) {
        if (flags & (O_CREAT | O_TMPFILE)) {
            return static_cast<mode_t>(va_arg(args, int));
        }
        return 0;
    }

    static int open_flags_from_fopen_mode(const char *mode);

    // 无 trampoline 时的 realpath：拼绝对路径并归一化，不解析符号链接、不校验存在性。
    static char *fallback_realpath(const char *path, char *resolved);

    // open 家族的最后一道改写：映射之后、下发内核之前替换路径。唯一注册者是 crc（把对 libc.so / libart.so 的只读打开换成内存镜像）。
    // path 是映射后即将下发的路径。nullptr 不改写；非 nullptr 需在本调用内有效。
    using OpenPathFilter = const char *(*)(const char *path, int flags);

    static void set_open_path_filter(OpenPathFilter filter);

    static const char *filter_open_path(const char *path, int flags);

    // 内核对象身份的视图修正，唯一注册者是 crc：只读 open 被换内容镜像后，fd 的 st_size / st_ino / readlink 路径任一处对不上即被判定伪造。
    using FdStatFilter = bool (*)(int fd, struct stat *info);
    using FdStatxFilter = bool (*)(int fd, struct statx *info);

    using PathViewFilter = const char *(*)(const char *path);

    using DirentHideFilter = bool (*)(const char *name);

    static void set_fd_stat_filter(FdStatFilter filter);
    static void set_fd_statx_filter(FdStatxFilter filter);
    static void set_path_view_filter(PathViewFilter filter);
    static void set_dirent_hide_filter(DirentHideFilter filter);

    static bool filter_fd_stat(int fd, struct stat *info);
    static bool filter_fd_statx(int fd, struct statx *info);
    static const char *filter_path_view(const char *path);

    // 原地压缩 getdents64 结果并返回新长度。返回 0 = 这批全隐藏，必须再读一次，不能当 EOF。
    static size_t filter_dirent_buffer(void *buffer, size_t length);

    static constexpr int kDirentFilterRetries = 8;

    static int hooked_open(const char *pathname, int flags, ...);
    static int hooked_openat(int dirfd, const char *pathname, int flags, ...);
    // FORTIFY 版：flags 含 O_CREAT/O_TMPFILE 时 libc 直接 __fortify_fatal，故无 mode。
    static int hooked_open_fortify(const char *pathname, int flags);
    static int hooked_openat_fortify(int dirfd, const char *pathname, int flags);
    static FILE *hooked_fopen(const char *pathname, const char *mode);
    static FILE *hooked_freopen(const char *pathname, const char *mode, FILE *stream);
    static int hooked_creat(const char *pathname, mode_t mode);

    static int hooked_access(const char *pathname, int mode);
    static int hooked_faccessat(int dirfd, const char *pathname, int mode, int flags);
    static int hooked_stat(const char *pathname, struct stat *buf);
    static int hooked_lstat(const char *pathname, struct stat *buf);
    static int hooked_fstatat(int dirfd, const char *pathname, struct stat *buf, int flags);
    static int hooked_fstat(int fd, struct stat *buf);
    static int hooked_statx(int dirfd, const char *pathname, int flags, unsigned int mask,
                            struct statx *buf);
    static int hooked_statfs(const char *pathname, struct statfs *buf);
    static int hooked_statvfs(const char *pathname, struct statvfs *buf);
    static long hooked_pathconf(const char *pathname, int name);

    static DIR *hooked_opendir(const char *pathname);
    static int hooked_scandir(const char *pathname, struct dirent ***name_list,
                              int (*filter)(const struct dirent *),
                              int (*compar)(const struct dirent **, const struct dirent **));
    static int hooked_scandirat(int dirfd, const char *pathname, struct dirent ***name_list,
                                int (*filter)(const struct dirent *),
                                int (*compar)(const struct dirent **, const struct dirent **));
    static ssize_t hooked_getdents64(int fd, void *dirp, size_t count);

    static int hooked_link(const char *oldpath, const char *newpath);
    static int hooked_linkat(int olddirfd, const char *oldpath, int newdirfd,
                             const char *newpath, int flags);
    static int hooked_symlink(const char *target, const char *linkpath);
    static int hooked_symlinkat(const char *target, int newdirfd, const char *linkpath);
    static ssize_t hooked_readlink(const char *pathname, char *buf, size_t bufsiz);
    static ssize_t hooked_readlinkat(int dirfd, const char *pathname, char *buf, size_t bufsiz);
    static ssize_t hooked_readlink_chk(const char *pathname, char *buf, size_t bufsiz,
                                       size_t buflen);
    static ssize_t hooked_readlinkat_chk(int dirfd, const char *pathname, char *buf,
                                         size_t bufsiz, size_t buflen);

    static int hooked_chown(const char *pathname, uid_t owner, gid_t group);
    static int hooked_lchown(const char *pathname, uid_t owner, gid_t group);
    static int hooked_fchownat(int dirfd, const char *pathname, uid_t owner, gid_t group,
                               int flags);
    static int hooked_utime(const char *pathname, const struct utimbuf *times);
    static int hooked_utimes(const char *pathname, const struct timeval times[2]);
    static int hooked_lutimes(const char *pathname, const struct timeval times[2]);
    static int hooked_futimesat(int dirfd, const char *pathname,
                                const struct timeval times[2]);
    static int hooked_utimensat(int dirfd, const char *pathname,
                                const struct timespec times[2], int flags);
    static int hooked_truncate(const char *pathname, off64_t length);

    static int hooked_unlink(const char *pathname);
    static int hooked_unlinkat(int dirfd, const char *pathname, int flags);
    static int hooked_remove(const char *pathname);
    static int hooked_rename(const char *oldpath, const char *newpath);
    static int hooked_renameat(int olddirfd, const char *oldpath, int newdirfd,
                               const char *newpath);
    static int hooked_renameat2(int olddirfd, const char *oldpath, int newdirfd,
                                const char *newpath, unsigned int flags);
    static int hooked_mkdir(const char *pathname, mode_t mode);
    static int hooked_mkdirat(int dirfd, const char *pathname, mode_t mode);
    static int hooked_rmdir(const char *pathname);
    static int hooked_mknod(const char *pathname, mode_t mode, dev_t dev);
    static int hooked_mknodat(int dirfd, const char *pathname, mode_t mode, dev_t dev);
    static int hooked_mkfifo(const char *pathname, mode_t mode);
    static int hooked_mkfifoat(int dirfd, const char *pathname, mode_t mode);

    static int hooked_chmod(const char *pathname, mode_t mode);
    static int hooked_fchmod(int fd, mode_t mode);
    static int hooked_fchmodat(int dirfd, const char *pathname, mode_t mode, int flags);
    static char *hooked_realpath(const char *path, char *resolved);

    static int hooked_mkstemp(char *path_template);
    static int hooked_mkostemp(char *path_template, int flags);
    static int hooked_mkstemps(char *path_template, int suffix_length);
    static int hooked_mkostemps(char *path_template, int suffix_length, int flags);
    static char *hooked_mkdtemp(char *path_template);
    static char *hooked_mktemp(char *path_template);

    static int hooked_mount(const char *source, const char *target, const char *filesystem_type,
                            unsigned long flags, const void *data);
    static int hooked_umount(const char *target);
    static int hooked_umount2(const char *target, int flags);
    static int hooked_chroot(const char *path);
    static int hooked_acct(const char *pathname);
    static int hooked_swapon(const char *path, int flags);
    static int hooked_swapoff(const char *path);
    static int hooked_quotactl(int cmd, const char *special, int id, char *addr);

    static int hooked_chdir(const char *pathname);
    static char *hooked_getcwd(char *buf, size_t size);
    static char *hooked_getcwd_chk(char *buf, size_t size, size_t buflen);

    static ssize_t hooked_getxattr(const char *pathname, const char *name, void *value,
                                   size_t size);
    static ssize_t hooked_lgetxattr(const char *pathname, const char *name, void *value,
                                    size_t size);
    static ssize_t hooked_setxattr(const char *pathname, const char *name, const void *value,
                                   size_t size, int flags);
    static ssize_t hooked_lsetxattr(const char *pathname, const char *name, const void *value,
                                    size_t size, int flags);
    static ssize_t hooked_listxattr(const char *pathname, char *list, size_t size);
    static ssize_t hooked_llistxattr(const char *pathname, char *list, size_t size);
    static int hooked_removexattr(const char *pathname, const char *name);
    static int hooked_lremovexattr(const char *pathname, const char *name);
    static int hooked_inotify_add_watch(int fd, const char *pathname, uint32_t mask);

    static int hooked_execve(const char *pathname, char *const argv[], char *const envp[]);
    // 装 hook 前调一次：定位 shim、发布快照（execve 在 vfork 子进程里不能分配/取锁）。
    static void prepare_exec_hook();

    static void init_file_redirect_hooks();

    // preload 入口。重定向配置由 link 先行写入快照，这里不读环境变量。
    static void preload_init();

};

}  // namespace box

#endif  // BOX_IO_IO_H
