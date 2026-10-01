#include "io_state.h"

namespace box::io {

// ---- 打开/创建 ----
HookSlot<OpenFunc> g_open;
HookSlot<OpenAtFunc> g_openat;
HookSlot<Open2Func> g_open2;
HookSlot<OpenAt2Func> g_openat2;
HookSlot<FopenFunc> g_fopen;
HookSlot<FreopenFunc> g_freopen;
HookSlot<CreatFunc> g_creat;
HookSlot<OpenFunc> g_open64;
HookSlot<OpenAtFunc> g_openat64;
HookSlot<FopenFunc> g_fopen64;
HookSlot<FreopenFunc> g_freopen64;
HookSlot<CreatFunc> g_creat64;

// ---- 状态/访问/文件系统信息 ----
HookSlot<AccessFunc> g_access;
HookSlot<FaccessatFunc> g_faccessat;
HookSlot<StatFunc> g_stat;
HookSlot<LstatFunc> g_lstat;
HookSlot<FstatatFunc> g_fstatat;
HookSlot<StatFunc> g_stat64;
HookSlot<LstatFunc> g_lstat64;
HookSlot<FstatatFunc> g_fstatat64;
HookSlot<StatxFunc> g_statx;
HookSlot<StatfsFunc> g_statfs;
HookSlot<StatfsFunc> g_statfs64;
HookSlot<StatvfsFunc> g_statvfs;
HookSlot<StatvfsFunc> g_statvfs64;
HookSlot<PathconfFunc> g_pathconf;

// ---- 目录枚举 ----
HookSlot<OpendirFunc> g_opendir;
HookSlot<ScandirFunc> g_scandir;
HookSlot<ScandirFunc> g_scandir64;
HookSlot<ScandiratFunc> g_scandirat;
HookSlot<ScandiratFunc> g_scandirat64;

// ---- 链接 ----
HookSlot<LinkFunc> g_link;
HookSlot<LinkatFunc> g_linkat;
HookSlot<SymlinkFunc> g_symlink;
HookSlot<SymlinkatFunc> g_symlinkat;
HookSlot<ReadlinkFunc> g_readlink;
HookSlot<ReadlinkatFunc> g_readlinkat;
HookSlot<ReadlinkChkFunc> g_readlink_chk;
HookSlot<ReadlinkatChkFunc> g_readlinkat_chk;

// ---- 属主/时间戳/截断 ----
HookSlot<ChownFunc> g_chown;
HookSlot<LchownFunc> g_lchown;
HookSlot<FchownatFunc> g_fchownat;
HookSlot<UtimeFunc> g_utime;
HookSlot<UtimesFunc> g_utimes;
HookSlot<LutimesFunc> g_lutimes;
HookSlot<FutimesatFunc> g_futimesat;
HookSlot<UtimensatFunc> g_utimensat;
HookSlot<TruncateFunc> g_truncate;
HookSlot<TruncateFunc> g_truncate_compat;

// ---- 删除/重命名/目录/特殊文件 ----
HookSlot<UnlinkFunc> g_unlink;
HookSlot<UnlinkatFunc> g_unlinkat;
HookSlot<RemoveFunc> g_remove;
HookSlot<RenameFunc> g_rename;
HookSlot<RenameatFunc> g_renameat;
HookSlot<Renameat2Func> g_renameat2;
HookSlot<MkdirFunc> g_mkdir;
HookSlot<MkdiratFunc> g_mkdirat;
HookSlot<RmdirFunc> g_rmdir;
HookSlot<MknodFunc> g_mknod;
HookSlot<MknodatFunc> g_mknodat;
HookSlot<MkfifoFunc> g_mkfifo;
HookSlot<MkfifoatFunc> g_mkfifoat;

// ---- 权限/路径解析 ----
HookSlot<ChmodFunc> g_chmod;
HookSlot<FchmodFunc> g_fchmod;
HookSlot<FchmodatFunc> g_fchmodat;
HookSlot<RealpathFunc> g_realpath;

// ---- 工作目录 ----
HookSlot<ChdirFunc> g_chdir;
HookSlot<GetcwdFunc> g_getcwd;
HookSlot<GetcwdChkFunc> g_getcwd_chk;

// ---- 进程加载 ----
HookSlot<ExecveFunc> g_execve;

// ---- 扩展属性/监听 ----
HookSlot<GetxattrFunc> g_getxattr;
HookSlot<GetxattrFunc> g_lgetxattr;
HookSlot<SetxattrFunc> g_setxattr;
HookSlot<SetxattrFunc> g_lsetxattr;
HookSlot<ListxattrFunc> g_listxattr;
HookSlot<ListxattrFunc> g_llistxattr;
HookSlot<RemovexattrFunc> g_removexattr;
HookSlot<RemovexattrFunc> g_lremovexattr;
HookSlot<InotifyAddWatchFunc> g_inotify_add_watch;

}  // namespace box::io
