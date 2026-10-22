#ifndef BOX_IO_IO_STATE_H
#define BOX_IO_IO_STATE_H

#include "hook/hook_slot.h"
#include "io_types.h"

// 全局 Hook 槽位：每个被 hook 的 libc 函数对应一个线程安全的 HookSlot。
// 安装线程写（publish），业务线程读（get）。
//
// HookSlot 来自通用 hook 框架（hook/hook_slot.h），这里只是把它带入 box::io
// 命名空间，业务代码可以继续使用 box::io::HookSlot；其它模块应直接使用
// box::hook::HookSlot。
namespace box::io {

using box::hook::HookSlot;

// ---- 打开/创建 ----
extern HookSlot<OpenFunc> g_open;
extern HookSlot<OpenAtFunc> g_openat;
extern HookSlot<Open2Func> g_open2;
extern HookSlot<OpenAt2Func> g_openat2;
extern HookSlot<FopenFunc> g_fopen;
extern HookSlot<FreopenFunc> g_freopen;
extern HookSlot<CreatFunc> g_creat;

// arm64(LP64) 上 *64 符号与基础符号结构布局一致，复用同一 Hook 实现，
// 由安装器按地址去重（同一地址只 Hook 一次）。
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
extern HookSlot<TruncateFunc> g_truncate_compat;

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

// ---- 工作目录 ----
extern HookSlot<ChdirFunc> g_chdir;
extern HookSlot<GetcwdFunc> g_getcwd;
extern HookSlot<GetcwdChkFunc> g_getcwd_chk;

// ---- 进程加载 ----
extern HookSlot<ExecveFunc> g_execve;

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

}  // namespace box::io

#endif  // BOX_IO_IO_STATE_H
