#ifndef BOX_IO_IO_STATE_H
#define BOX_IO_IO_STATE_H

#include "hook/hook_slot.h"
#include "io_types.h"

// 全局 Hook 槽位：每个被 hook 的 libc 函数一个线程安全的 HookSlot。
// 安装线程 publish，业务线程 get；未发布时 get() 返回 nullptr，调用方走裸 syscall。
namespace box::io {

using box::hook::HookSlot;

// ---- 打开/创建 ----
extern HookSlot<OpenFunc> g_open;
extern HookSlot<OpenAtFunc> g_openat;
// FORTIFY 两参版本（__open_2 / __openat_2）。
extern HookSlot<OpenFortifyFunc> g_open_fortify;
extern HookSlot<OpenAtFortifyFunc> g_openat_fortify;
extern HookSlot<FopenFunc> g_fopen;
extern HookSlot<FreopenFunc> g_freopen;
extern HookSlot<CreatFunc> g_creat;

// arm64(LP64) 上 *64 符号与基础符号同地址，复用同一实现，由安装器去重。
extern HookSlot<OpenFunc> g_open64;
extern HookSlot<OpenAtFunc> g_openat64;
extern HookSlot<FopenFunc> g_fopen64;
extern HookSlot<FreopenFunc> g_freopen64;
extern HookSlot<CreatFunc> g_creat64;

// ---- 状态/访问/文件系统信息 ----
extern HookSlot<AccessFunc> g_access;
extern HookSlot<FaccessatFunc> g_faccessat;
extern HookSlot<StatFunc> g_stat;
extern HookSlot<LstatFunc> g_lstat;
extern HookSlot<FstatatFunc> g_fstatat;
// arm64 上 fstat64 与 fstat 同址，由安装器去重。
extern HookSlot<FstatFunc> g_fstat;
extern HookSlot<FstatFunc> g_fstat64;
extern HookSlot<StatFunc> g_stat64;
extern HookSlot<LstatFunc> g_lstat64;
extern HookSlot<FstatatFunc> g_fstatat64;
extern HookSlot<StatxFunc> g_statx;
extern HookSlot<StatfsFunc> g_statfs;
extern HookSlot<StatfsFunc> g_statfs64;
extern HookSlot<StatvfsFunc> g_statvfs;
extern HookSlot<StatvfsFunc> g_statvfs64;
extern HookSlot<PathconfFunc> g_pathconf;

// ---- 目录枚举 ----
extern HookSlot<OpendirFunc> g_opendir;
extern HookSlot<ScandirFunc> g_scandir;
extern HookSlot<ScandirFunc> g_scandir64;
extern HookSlot<ScandiratFunc> g_scandirat;
extern HookSlot<ScandiratFunc> g_scandirat64;
extern HookSlot<Getdents64Func> g_getdents64;

// ---- 链接 ----
extern HookSlot<LinkFunc> g_link;
extern HookSlot<LinkatFunc> g_linkat;
extern HookSlot<SymlinkFunc> g_symlink;
extern HookSlot<SymlinkatFunc> g_symlinkat;
extern HookSlot<ReadlinkFunc> g_readlink;
extern HookSlot<ReadlinkatFunc> g_readlinkat;
extern HookSlot<ReadlinkChkFunc> g_readlink_chk;
extern HookSlot<ReadlinkatChkFunc> g_readlinkat_chk;

// ---- 属主/时间戳/截断 ----
extern HookSlot<ChownFunc> g_chown;
extern HookSlot<LchownFunc> g_lchown;
extern HookSlot<FchownatFunc> g_fchownat;
extern HookSlot<UtimeFunc> g_utime;
extern HookSlot<UtimesFunc> g_utimes;
extern HookSlot<LutimesFunc> g_lutimes;
extern HookSlot<FutimesatFunc> g_futimesat;
extern HookSlot<UtimensatFunc> g_utimensat;
extern HookSlot<TruncateFunc> g_truncate;
// bionic 在 LP64 把 truncate() __RENAME 成 truncate64()，但 truncate 符号仍存在。
extern HookSlot<TruncateFunc> g_truncate_legacy;

// ---- 删除/重命名/目录/特殊文件 ----
extern HookSlot<UnlinkFunc> g_unlink;
extern HookSlot<UnlinkatFunc> g_unlinkat;
extern HookSlot<RemoveFunc> g_remove;
extern HookSlot<RenameFunc> g_rename;
extern HookSlot<RenameatFunc> g_renameat;
extern HookSlot<Renameat2Func> g_renameat2;
extern HookSlot<MkdirFunc> g_mkdir;
extern HookSlot<MkdiratFunc> g_mkdirat;
extern HookSlot<RmdirFunc> g_rmdir;
extern HookSlot<MknodFunc> g_mknod;
extern HookSlot<MknodatFunc> g_mknodat;
extern HookSlot<MkfifoFunc> g_mkfifo;
extern HookSlot<MkfifoatFunc> g_mkfifoat;

// ---- 权限/路径解析 ----
extern HookSlot<ChmodFunc> g_chmod;
extern HookSlot<FchmodFunc> g_fchmod;
extern HookSlot<FchmodatFunc> g_fchmodat;
extern HookSlot<RealpathFunc> g_realpath;

// ---- 临时文件模板 ----
extern HookSlot<MkstempFunc> g_mkstemp;
extern HookSlot<MkostempFunc> g_mkostemp;
extern HookSlot<MkstempsFunc> g_mkstemps;
extern HookSlot<MkostempsFunc> g_mkostemps;
extern HookSlot<MkdtempFunc> g_mkdtemp;
extern HookSlot<MktempFunc> g_mktemp;
extern HookSlot<MkstempFunc> g_mkstemp64;
extern HookSlot<MkostempFunc> g_mkostemp64;
extern HookSlot<MkstempsFunc> g_mkstemps64;
extern HookSlot<MkostempsFunc> g_mkostemps64;

// ---- 挂载/命名空间/配额 ----
extern HookSlot<MountFunc> g_mount;
extern HookSlot<UmountFunc> g_umount;
extern HookSlot<Umount2Func> g_umount2;
extern HookSlot<ChrootFunc> g_chroot;
extern HookSlot<AcctFunc> g_acct;
extern HookSlot<SwaponFunc> g_swapon;
extern HookSlot<SwapoffFunc> g_swapoff;
extern HookSlot<QuotactlFunc> g_quotactl;

// ---- 工作目录 ----
extern HookSlot<ChdirFunc> g_chdir;
extern HookSlot<GetcwdFunc> g_getcwd;
extern HookSlot<GetcwdChkFunc> g_getcwd_chk;

// ---- 扩展属性/监听 ----
extern HookSlot<GetxattrFunc> g_getxattr;
extern HookSlot<GetxattrFunc> g_lgetxattr;
extern HookSlot<SetxattrFunc> g_setxattr;
extern HookSlot<SetxattrFunc> g_lsetxattr;
extern HookSlot<ListxattrFunc> g_listxattr;
extern HookSlot<ListxattrFunc> g_llistxattr;
extern HookSlot<RemovexattrFunc> g_removexattr;
extern HookSlot<RemovexattrFunc> g_lremovexattr;
extern HookSlot<InotifyAddWatchFunc> g_inotify_add_watch;

// ---- 进程加载 ----
extern HookSlot<ExecveFunc> g_execve;

}  // namespace box::io

#endif  // BOX_IO_IO_STATE_H
