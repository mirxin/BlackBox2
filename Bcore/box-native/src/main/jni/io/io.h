#ifndef BOX_IO_IO_H
#define BOX_IO_IO_H

#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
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

#include "common/containers.h"
#include "hook/hook.h"

#ifdef __cplusplus
extern "C" {
#endif

// io 层：guest 路径重定向、视图修正、以及对 libc 路径/元数据函数的整套 hook。
//
// 每个被 hook 的函数一个槽（box_hook_slot_t）：未发布时取到 NULL，调用方走裸
// syscall 降级 —— 这些函数正被 inline hook，trampoline 没就位时调同名函数会重入。

// 被 hook 的 libc 函数原型。libc.map.txt 里标 `# arm x86` 的符号（__open/__openat/
// __getcwd）在 arm64 不导出。
typedef int (*box_io_open_fn)(const char *, int, ...);
typedef int (*box_io_openat_fn)(int, const char *, int, ...);
typedef int (*box_io_open_fortify_fn)(const char *, int);
typedef int (*box_io_openat_fortify_fn)(int, const char *, int);
typedef FILE *(*box_io_fopen_fn)(const char *, const char *);
typedef FILE *(*box_io_freopen_fn)(const char *, const char *, FILE *);
typedef int (*box_io_creat_fn)(const char *, mode_t);

typedef int (*box_io_access_fn)(const char *, int);
typedef int (*box_io_faccessat_fn)(int, const char *, int, int);
typedef int (*box_io_stat_fn)(const char *, struct stat *);
typedef int (*box_io_fstatat_fn)(int, const char *, struct stat *, int);
typedef int (*box_io_fstat_fn)(int, struct stat *);
typedef int (*box_io_statx_fn)(int, const char *, int, unsigned int, struct statx *);
typedef int (*box_io_statfs_fn)(const char *, struct statfs *);
typedef int (*box_io_statvfs_fn)(const char *, struct statvfs *);
typedef long (*box_io_pathconf_fn)(const char *, int);

typedef DIR *(*box_io_opendir_fn)(const char *);
typedef int (*box_io_scandir_fn)(const char *, struct dirent ***,
                                 int (*)(const struct dirent *),
                                 int (*)(const struct dirent **, const struct dirent **));
typedef int (*box_io_scandirat_fn)(int, const char *, struct dirent ***,
                                   int (*)(const struct dirent *),
                                   int (*)(const struct dirent **, const struct dirent **));
typedef ssize_t (*box_io_getdents64_fn)(int, void *, size_t);

typedef int (*box_io_link_fn)(const char *, const char *);
typedef int (*box_io_linkat_fn)(int, const char *, int, const char *, int);
typedef int (*box_io_symlink_fn)(const char *, const char *);
typedef int (*box_io_symlinkat_fn)(const char *, int, const char *);
typedef ssize_t (*box_io_readlink_fn)(const char *, char *, size_t);
typedef ssize_t (*box_io_readlinkat_fn)(int, const char *, char *, size_t);
typedef ssize_t (*box_io_readlink_chk_fn)(const char *, char *, size_t, size_t);
typedef ssize_t (*box_io_readlinkat_chk_fn)(int, const char *, char *, size_t, size_t);

typedef int (*box_io_chown_fn)(const char *, uid_t, gid_t);
typedef int (*box_io_fchownat_fn)(int, const char *, uid_t, gid_t, int);
typedef int (*box_io_utime_fn)(const char *, const struct utimbuf *);
typedef int (*box_io_utimes_fn)(const char *, const struct timeval[2]);
typedef int (*box_io_futimesat_fn)(int, const char *, const struct timeval[2]);
typedef int (*box_io_utimensat_fn)(int, const char *, const struct timespec[2], int);
typedef int (*box_io_truncate_fn)(const char *, off64_t);

typedef int (*box_io_unlink_fn)(const char *);
typedef int (*box_io_unlinkat_fn)(int, const char *, int);
typedef int (*box_io_rename_fn)(const char *, const char *);
typedef int (*box_io_renameat_fn)(int, const char *, int, const char *);
typedef int (*box_io_renameat2_fn)(int, const char *, int, const char *, unsigned int);
typedef int (*box_io_mkdir_fn)(const char *, mode_t);
typedef int (*box_io_mkdirat_fn)(int, const char *, mode_t);
typedef int (*box_io_rmdir_fn)(const char *);
typedef int (*box_io_mknod_fn)(const char *, mode_t, dev_t);
typedef int (*box_io_mknodat_fn)(int, const char *, mode_t, dev_t);
typedef int (*box_io_mkfifo_fn)(const char *, mode_t);
typedef int (*box_io_mkfifoat_fn)(int, const char *, mode_t);

typedef int (*box_io_chmod_fn)(const char *, mode_t);
typedef int (*box_io_fchmod_fn)(int, mode_t);
typedef int (*box_io_fchmodat_fn)(int, const char *, mode_t, int);
typedef char *(*box_io_realpath_fn)(const char *, char *);

typedef int (*box_io_mkstemp_fn)(char *);
typedef int (*box_io_mkostemp_fn)(char *, int);
typedef int (*box_io_mkstemps_fn)(char *, int);
typedef int (*box_io_mkostemps_fn)(char *, int, int);
typedef char *(*box_io_mkdtemp_fn)(char *);
typedef char *(*box_io_mktemp_fn)(char *);

typedef int (*box_io_mount_fn)(const char *, const char *, const char *, unsigned long,
                               const void *);
typedef int (*box_io_umount_fn)(const char *);
typedef int (*box_io_umount2_fn)(const char *, int);
typedef int (*box_io_chroot_fn)(const char *);
typedef int (*box_io_acct_fn)(const char *);
typedef int (*box_io_swapon_fn)(const char *, int);
typedef int (*box_io_swapoff_fn)(const char *);
typedef int (*box_io_quotactl_fn)(int, const char *, int, char *);

typedef ssize_t (*box_io_getxattr_fn)(const char *, const char *, void *, size_t);
typedef ssize_t (*box_io_setxattr_fn)(const char *, const char *, const void *, size_t, int);
typedef ssize_t (*box_io_listxattr_fn)(const char *, char *, size_t);
typedef int (*box_io_removexattr_fn)(const char *, const char *);
typedef int (*box_io_inotify_add_watch_fn)(int, const char *, uint32_t);

// 被 hook 函数的槽：每个符号一个，安装时由 hook 层写入 trampoline。
extern box_hook_slot_t g_io_open;
extern box_hook_slot_t g_io_openat;
extern box_hook_slot_t g_io_open_fortify;
extern box_hook_slot_t g_io_openat_fortify;
extern box_hook_slot_t g_io_fopen;
extern box_hook_slot_t g_io_freopen;
extern box_hook_slot_t g_io_creat;

extern box_hook_slot_t g_io_open64;
extern box_hook_slot_t g_io_openat64;
extern box_hook_slot_t g_io_fopen64;
extern box_hook_slot_t g_io_freopen64;
extern box_hook_slot_t g_io_creat64;

extern box_hook_slot_t g_io_access;
extern box_hook_slot_t g_io_faccessat;
extern box_hook_slot_t g_io_stat;
extern box_hook_slot_t g_io_lstat;
extern box_hook_slot_t g_io_fstatat;
extern box_hook_slot_t g_io_fstat;
extern box_hook_slot_t g_io_fstat64;
extern box_hook_slot_t g_io_stat64;
extern box_hook_slot_t g_io_lstat64;
extern box_hook_slot_t g_io_fstatat64;
extern box_hook_slot_t g_io_statx;
extern box_hook_slot_t g_io_statfs;
extern box_hook_slot_t g_io_statfs64;
extern box_hook_slot_t g_io_statvfs;
extern box_hook_slot_t g_io_statvfs64;
extern box_hook_slot_t g_io_pathconf;

extern box_hook_slot_t g_io_opendir;
extern box_hook_slot_t g_io_scandir;
extern box_hook_slot_t g_io_scandir64;
extern box_hook_slot_t g_io_scandirat;
extern box_hook_slot_t g_io_scandirat64;
extern box_hook_slot_t g_io_getdents64;

extern box_hook_slot_t g_io_link;
extern box_hook_slot_t g_io_linkat;
extern box_hook_slot_t g_io_symlink;
extern box_hook_slot_t g_io_symlinkat;
extern box_hook_slot_t g_io_readlink;
extern box_hook_slot_t g_io_readlinkat;
extern box_hook_slot_t g_io_readlink_chk;
extern box_hook_slot_t g_io_readlinkat_chk;

extern box_hook_slot_t g_io_chown;
extern box_hook_slot_t g_io_lchown;
extern box_hook_slot_t g_io_fchownat;
extern box_hook_slot_t g_io_utime;
extern box_hook_slot_t g_io_utimes;
extern box_hook_slot_t g_io_lutimes;
extern box_hook_slot_t g_io_futimesat;
extern box_hook_slot_t g_io_utimensat;
extern box_hook_slot_t g_io_truncate;
extern box_hook_slot_t g_io_truncate_legacy;

extern box_hook_slot_t g_io_unlink;
extern box_hook_slot_t g_io_unlinkat;
extern box_hook_slot_t g_io_remove;
extern box_hook_slot_t g_io_rename;
extern box_hook_slot_t g_io_renameat;
extern box_hook_slot_t g_io_renameat2;
extern box_hook_slot_t g_io_mkdir;
extern box_hook_slot_t g_io_mkdirat;
extern box_hook_slot_t g_io_rmdir;
extern box_hook_slot_t g_io_mknod;
extern box_hook_slot_t g_io_mknodat;
extern box_hook_slot_t g_io_mkfifo;
extern box_hook_slot_t g_io_mkfifoat;

extern box_hook_slot_t g_io_chmod;
extern box_hook_slot_t g_io_fchmod;
extern box_hook_slot_t g_io_fchmodat;
extern box_hook_slot_t g_io_realpath;

extern box_hook_slot_t g_io_mkstemp;
extern box_hook_slot_t g_io_mkostemp;
extern box_hook_slot_t g_io_mkstemps;
extern box_hook_slot_t g_io_mkostemps;
extern box_hook_slot_t g_io_mkdtemp;
extern box_hook_slot_t g_io_mktemp;
extern box_hook_slot_t g_io_mkstemp64;
extern box_hook_slot_t g_io_mkostemp64;
extern box_hook_slot_t g_io_mkstemps64;
extern box_hook_slot_t g_io_mkostemps64;

extern box_hook_slot_t g_io_mount;
extern box_hook_slot_t g_io_umount;
extern box_hook_slot_t g_io_umount2;
extern box_hook_slot_t g_io_chroot;
extern box_hook_slot_t g_io_acct;
extern box_hook_slot_t g_io_swapon;
extern box_hook_slot_t g_io_swapoff;
extern box_hook_slot_t g_io_quotactl;

extern box_hook_slot_t g_io_chdir;
extern box_hook_slot_t g_io_getcwd;
extern box_hook_slot_t g_io_getcwd_chk;

extern box_hook_slot_t g_io_getxattr;
extern box_hook_slot_t g_io_lgetxattr;
extern box_hook_slot_t g_io_setxattr;
extern box_hook_slot_t g_io_lsetxattr;
extern box_hook_slot_t g_io_listxattr;
extern box_hook_slot_t g_io_llistxattr;
extern box_hook_slot_t g_io_removexattr;
extern box_hook_slot_t g_io_lremovexattr;
extern box_hook_slot_t g_io_inotify_add_watch;

void box_io_set_redirect_user_id(int user_id);
void box_io_set_internal_directory_prefix(const char *prefix);
void box_io_set_external_directory_prefix(const char *prefix);
void box_io_set_host_package_name(const char *package);
// 本进程虚拟号（来自 link 的 clientconfig），execve 时写进子进程的 BOX_VPID。
void box_io_set_vpid(int vpid);

typedef struct box_io_redirect_snapshot {
    int user_id;
    int vpid;
    char internal_prefix[PATH_MAX];
    char external_prefix[PATH_MAX];
    char host_package[256];
} box_io_redirect_snapshot_t;

const box_io_redirect_snapshot_t *box_io_redirect_snapshot(void);
void box_io_refresh_redirect_snapshot(void);

// 一次性提交整组重定向配置（同一把锁、只发布一次快照）。
// user_id/vpid < 0、字符串为 NULL 或空串表示该项保持当前值不变。
// 逐个 setter 会发布半成品快照：internal_prefix 已生效而 host_package 还没到时，
// 宿主自己的 /data/data/<host> 会被错误地映射进虚拟树。
typedef struct box_io_redirect_config {
    int user_id;
    int vpid;
    const char *internal_prefix;
    const char *external_prefix;
    const char *host_package;
} box_io_redirect_config_t;

void box_io_configure_redirect(const box_io_redirect_config_t *config);

// 命中写 storage 并返回其内容。会 malloc，**不能在 vfork 子进程里用**。
const char *box_io_apply_redirect(const char *path, box_buf_t *storage);

// vfork 安全：线程局部槽池，零分配零加锁；槽位只 8 个且会被覆盖，跨深层调用长期
// 保存须用 box_buf_t 版。
const char *box_io_apply_redirect_buf(const char *path);

typedef struct box_io_at_path_view {
    int dirfd;
    const char *original;
    const char *mapped;
} box_io_at_path_view_t;

// 取 view 里最终该用的路径（mapped 优先）。
const char *box_io_at_path_view_path(const box_io_at_path_view_t *view);

box_io_at_path_view_t box_io_redirect_at_path_buf(int dirfd, const char *pathname);

const char *box_io_apply_redirect_into(const char *path, char *out, size_t out_size);
const char *box_io_reverse_redirect_into(const char *path, char *out, size_t out_size);
// 反向映射到线程局部路径槽（vfork 安全）。不在虚拟根下或超长返回 NULL。
const char *box_io_reverse_redirect_buf(const char *path);
// 取一个线程局部 PATH_MAX 槽给 io hook 当临时缓冲，减少独立的静态 TLS（§5.5）。
char *box_io_scratch_path_slot(void);
bool box_io_is_virtual_path(const char *path);

// guest → 真实路径映射（纯函数）。与 PathRedirect.java 一一对应，必须同步修改。
bool box_io_map_guest_path(const char *absolute_path, const box_io_redirect_snapshot_t *config,
                           char *out, size_t out_size);

bool box_io_path_is_virtual_under(const char *path, const box_io_redirect_snapshot_t *config);

const char *box_io_reverse_map_path(const char *path, const box_io_redirect_snapshot_t *config,
                                    char *out, size_t out_size);

// dirfd + 相对路径 → guest 视角绝对路径。全程只用裸 syscall 与反向重定向，不重入 libc。
bool box_io_resolve_at_path_into(int dirfd, const char *pathname, char *out, size_t out_size);

mode_t box_io_take_open_mode(int flags, va_list args);

int box_io_open_flags_from_fopen_mode(const char *mode);

// 无 trampoline 时的 realpath：拼绝对路径并归一化，不解析符号链接、不校验存在性。
char *box_io_fallback_realpath(const char *path, char *resolved);

// open 家族的最后一道改写：映射之后、下发内核之前替换路径。唯一注册者是 crc（把对
// libc.so / libart.so 的只读打开换成内存镜像）。
// path 是映射后即将下发的路径。NULL 不改写；非 NULL 需在本调用内有效。
typedef const char *(*box_io_open_path_filter_t)(const char *path, int flags);
void box_io_set_open_path_filter(box_io_open_path_filter_t filter);
const char *box_io_filter_open_path(const char *path, int flags);

// 内核对象身份的视图修正，唯一注册者是 crc：只读 open 被换内容镜像后，fd 的
// st_size / st_ino / readlink 路径任一处对不上即被判定伪造。
typedef bool (*box_io_fd_stat_filter_t)(int fd, struct stat *info);
typedef bool (*box_io_fd_statx_filter_t)(int fd, struct statx *info);
typedef const char *(*box_io_path_view_filter_t)(const char *path);
typedef bool (*box_io_dirent_hide_filter_t)(const char *name);

void box_io_set_fd_stat_filter(box_io_fd_stat_filter_t filter);
void box_io_set_fd_statx_filter(box_io_fd_statx_filter_t filter);
void box_io_set_path_view_filter(box_io_path_view_filter_t filter);
void box_io_set_dirent_hide_filter(box_io_dirent_hide_filter_t filter);

bool box_io_filter_fd_stat(int fd, struct stat *info);
bool box_io_filter_fd_statx(int fd, struct statx *info);
const char *box_io_filter_path_view(const char *path);

// 原地压缩 getdents64 结果并返回新长度。返回 0 = 这批全隐藏，必须再读一次，不能当 EOF。
size_t box_io_filter_dirent_buffer(void *buffer, size_t length);

#define BOX_IO_DIRENT_FILTER_RETRIES 8

int hooked_open(const char *pathname, int flags, ...);
int hooked_openat(int dirfd, const char *pathname, int flags, ...);
// FORTIFY 版：flags 含 O_CREAT/O_TMPFILE 时 libc 直接 __fortify_fatal，故无 mode。
int hooked_open_fortify(const char *pathname, int flags);
int hooked_openat_fortify(int dirfd, const char *pathname, int flags);
FILE *hooked_fopen(const char *pathname, const char *mode);
FILE *hooked_freopen(const char *pathname, const char *mode, FILE *stream);
int hooked_creat(const char *pathname, mode_t mode);

int hooked_access(const char *pathname, int mode);
int hooked_faccessat(int dirfd, const char *pathname, int mode, int flags);
int hooked_stat(const char *pathname, struct stat *buf);
int hooked_lstat(const char *pathname, struct stat *buf);
int hooked_fstatat(int dirfd, const char *pathname, struct stat *buf, int flags);
int hooked_fstat(int fd, struct stat *buf);
int hooked_statx(int dirfd, const char *pathname, int flags, unsigned int mask,
                 struct statx *buf);
int hooked_statfs(const char *pathname, struct statfs *buf);
int hooked_statvfs(const char *pathname, struct statvfs *buf);
long hooked_pathconf(const char *pathname, int name);

DIR *hooked_opendir(const char *pathname);
int hooked_scandir(const char *pathname, struct dirent ***name_list,
                   int (*filter)(const struct dirent *),
                   int (*compar)(const struct dirent **, const struct dirent **));
int hooked_scandirat(int dirfd, const char *pathname, struct dirent ***name_list,
                     int (*filter)(const struct dirent *),
                     int (*compar)(const struct dirent **, const struct dirent **));
ssize_t hooked_getdents64(int fd, void *dirp, size_t count);

int hooked_link(const char *oldpath, const char *newpath);
int hooked_linkat(int olddirfd, const char *oldpath, int newdirfd, const char *newpath,
                  int flags);
int hooked_symlink(const char *target, const char *linkpath);
int hooked_symlinkat(const char *target, int newdirfd, const char *linkpath);
ssize_t hooked_readlink(const char *pathname, char *buf, size_t bufsiz);
ssize_t hooked_readlinkat(int dirfd, const char *pathname, char *buf, size_t bufsiz);
ssize_t hooked_readlink_chk(const char *pathname, char *buf, size_t bufsiz, size_t buflen);
ssize_t hooked_readlinkat_chk(int dirfd, const char *pathname, char *buf, size_t bufsiz,
                              size_t buflen);

int hooked_chown(const char *pathname, uid_t owner, gid_t group);
int hooked_lchown(const char *pathname, uid_t owner, gid_t group);
int hooked_fchownat(int dirfd, const char *pathname, uid_t owner, gid_t group, int flags);
int hooked_utime(const char *pathname, const struct utimbuf *times);
int hooked_utimes(const char *pathname, const struct timeval times[2]);
int hooked_lutimes(const char *pathname, const struct timeval times[2]);
int hooked_futimesat(int dirfd, const char *pathname, const struct timeval times[2]);
int hooked_utimensat(int dirfd, const char *pathname, const struct timespec times[2],
                     int flags);
int hooked_truncate(const char *pathname, off64_t length);

int hooked_unlink(const char *pathname);
int hooked_unlinkat(int dirfd, const char *pathname, int flags);
int hooked_remove(const char *pathname);
int hooked_rename(const char *oldpath, const char *newpath);
int hooked_renameat(int olddirfd, const char *oldpath, int newdirfd, const char *newpath);
int hooked_renameat2(int olddirfd, const char *oldpath, int newdirfd, const char *newpath,
                     unsigned int flags);
int hooked_mkdir(const char *pathname, mode_t mode);
int hooked_mkdirat(int dirfd, const char *pathname, mode_t mode);
int hooked_rmdir(const char *pathname);
int hooked_mknod(const char *pathname, mode_t mode, dev_t dev);
int hooked_mknodat(int dirfd, const char *pathname, mode_t mode, dev_t dev);
int hooked_mkfifo(const char *pathname, mode_t mode);
int hooked_mkfifoat(int dirfd, const char *pathname, mode_t mode);

int hooked_chmod(const char *pathname, mode_t mode);
int hooked_fchmod(int fd, mode_t mode);
int hooked_fchmodat(int dirfd, const char *pathname, mode_t mode, int flags);
char *hooked_realpath(const char *path, char *resolved);

int hooked_mkstemp(char *path_template);
int hooked_mkostemp(char *path_template, int flags);
int hooked_mkstemps(char *path_template, int suffix_length);
int hooked_mkostemps(char *path_template, int suffix_length, int flags);
char *hooked_mkdtemp(char *path_template);
char *hooked_mktemp(char *path_template);

int hooked_mount(const char *source, const char *target, const char *filesystem_type,
                 unsigned long flags, const void *data);
int hooked_umount(const char *target);
int hooked_umount2(const char *target, int flags);
int hooked_chroot(const char *path);
int hooked_acct(const char *pathname);
int hooked_swapon(const char *path, int flags);
int hooked_swapoff(const char *path);
int hooked_quotactl(int cmd, const char *special, int id, char *addr);

int hooked_chdir(const char *pathname);
char *hooked_getcwd(char *buf, size_t size);
char *hooked_getcwd_chk(char *buf, size_t size, size_t buflen);

ssize_t hooked_getxattr(const char *pathname, const char *name, void *value, size_t size);
ssize_t hooked_lgetxattr(const char *pathname, const char *name, void *value, size_t size);
ssize_t hooked_setxattr(const char *pathname, const char *name, const void *value, size_t size,
                        int flags);
ssize_t hooked_lsetxattr(const char *pathname, const char *name, const void *value, size_t size,
                         int flags);
ssize_t hooked_listxattr(const char *pathname, char *list, size_t size);
ssize_t hooked_llistxattr(const char *pathname, char *list, size_t size);
int hooked_removexattr(const char *pathname, const char *name);
int hooked_lremovexattr(const char *pathname, const char *name);
int hooked_inotify_add_watch(int fd, const char *pathname, uint32_t mask);

void box_io_init_file_redirect_hooks(void);

// preload 入口。重定向配置由 link 先行写入快照，这里不读环境变量。
void box_io_preload_init(void);

#ifdef __cplusplus
}
#endif

#endif  // BOX_IO_IO_H
