#ifndef BOX_IO_IO_STATE_H
#define BOX_IO_IO_STATE_H

#include "hook_slot.h"
#include "io_types.h"

// 全局 Hook 槽位：每个被 hook 的 libc 函数对应一个线程安全的 HookSlot。
// 安装线程写（publish），业务线程读（get）。
namespace box::io {

extern HookSlot<OpenFunc> g_open;
extern HookSlot<OpenAtFunc> g_openat;
extern HookSlot<FopenFunc> g_fopen;

extern HookSlot<AccessFunc> g_access;
extern HookSlot<FaccessatFunc> g_faccessat;
extern HookSlot<StatFunc> g_stat;
extern HookSlot<LstatFunc> g_lstat;
extern HookSlot<FstatatFunc> g_fstatat;

extern HookSlot<UnlinkFunc> g_unlink;
extern HookSlot<UnlinkatFunc> g_unlinkat;
extern HookSlot<RemoveFunc> g_remove;
extern HookSlot<RenameFunc> g_rename;
extern HookSlot<RenameatFunc> g_renameat;
extern HookSlot<MkdirFunc> g_mkdir;
extern HookSlot<MkdiratFunc> g_mkdirat;
extern HookSlot<RmdirFunc> g_rmdir;

extern HookSlot<ChmodFunc> g_chmod;
extern HookSlot<FchmodFunc> g_fchmod;
extern HookSlot<FchmodatFunc> g_fchmodat;
extern HookSlot<RealpathFunc> g_realpath;

}  // namespace box::io

#endif  // BOX_IO_IO_STATE_H
