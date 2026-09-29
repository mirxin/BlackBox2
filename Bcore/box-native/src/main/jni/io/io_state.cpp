#include "io_state.h"

namespace box::io {

HookSlot<OpenFunc> g_open;
HookSlot<OpenAtFunc> g_openat;
HookSlot<FopenFunc> g_fopen;

HookSlot<AccessFunc> g_access;
HookSlot<FaccessatFunc> g_faccessat;
HookSlot<StatFunc> g_stat;
HookSlot<LstatFunc> g_lstat;
HookSlot<FstatatFunc> g_fstatat;

HookSlot<UnlinkFunc> g_unlink;
HookSlot<UnlinkatFunc> g_unlinkat;
HookSlot<RemoveFunc> g_remove;
HookSlot<RenameFunc> g_rename;
HookSlot<RenameatFunc> g_renameat;
HookSlot<MkdirFunc> g_mkdir;
HookSlot<MkdiratFunc> g_mkdirat;
HookSlot<RmdirFunc> g_rmdir;

HookSlot<ChmodFunc> g_chmod;
HookSlot<FchmodFunc> g_fchmod;
HookSlot<FchmodatFunc> g_fchmodat;
HookSlot<RealpathFunc> g_realpath;

}  // namespace box::io
