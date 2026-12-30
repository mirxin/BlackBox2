/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
#include "io/io.h"


box_hook_slot_t g_io_open;
box_hook_slot_t g_io_openat;
box_hook_slot_t g_io_open_fortify;
box_hook_slot_t g_io_openat_fortify;
box_hook_slot_t g_io_fopen;
box_hook_slot_t g_io_freopen;
box_hook_slot_t g_io_creat;

box_hook_slot_t g_io_open64;
box_hook_slot_t g_io_openat64;
box_hook_slot_t g_io_fopen64;
box_hook_slot_t g_io_freopen64;
box_hook_slot_t g_io_creat64;

box_hook_slot_t g_io_access;
box_hook_slot_t g_io_faccessat;
box_hook_slot_t g_io_stat;
box_hook_slot_t g_io_lstat;
box_hook_slot_t g_io_fstatat;
box_hook_slot_t g_io_fstat;
box_hook_slot_t g_io_fstat64;
box_hook_slot_t g_io_stat64;
box_hook_slot_t g_io_lstat64;
box_hook_slot_t g_io_fstatat64;
box_hook_slot_t g_io_statx;
box_hook_slot_t g_io_statfs;
box_hook_slot_t g_io_statfs64;
box_hook_slot_t g_io_statvfs;
box_hook_slot_t g_io_statvfs64;
box_hook_slot_t g_io_pathconf;

box_hook_slot_t g_io_opendir;
box_hook_slot_t g_io_scandir;
box_hook_slot_t g_io_scandir64;
box_hook_slot_t g_io_scandirat;
box_hook_slot_t g_io_scandirat64;
box_hook_slot_t g_io_getdents64;

box_hook_slot_t g_io_link;
box_hook_slot_t g_io_linkat;
box_hook_slot_t g_io_symlink;
box_hook_slot_t g_io_symlinkat;
box_hook_slot_t g_io_readlink;
box_hook_slot_t g_io_readlinkat;
box_hook_slot_t g_io_readlink_chk;
box_hook_slot_t g_io_readlinkat_chk;

box_hook_slot_t g_io_chown;
box_hook_slot_t g_io_lchown;
box_hook_slot_t g_io_fchownat;
box_hook_slot_t g_io_utime;
box_hook_slot_t g_io_utimes;
box_hook_slot_t g_io_lutimes;
box_hook_slot_t g_io_futimesat;
box_hook_slot_t g_io_utimensat;
box_hook_slot_t g_io_truncate;
box_hook_slot_t g_io_truncate_legacy;

box_hook_slot_t g_io_unlink;
box_hook_slot_t g_io_unlinkat;
box_hook_slot_t g_io_remove;
box_hook_slot_t g_io_rename;
box_hook_slot_t g_io_renameat;
box_hook_slot_t g_io_renameat2;
box_hook_slot_t g_io_mkdir;
box_hook_slot_t g_io_mkdirat;
box_hook_slot_t g_io_rmdir;
box_hook_slot_t g_io_mknod;
box_hook_slot_t g_io_mknodat;
box_hook_slot_t g_io_mkfifo;
box_hook_slot_t g_io_mkfifoat;

box_hook_slot_t g_io_chmod;
box_hook_slot_t g_io_fchmod;
box_hook_slot_t g_io_fchmodat;
box_hook_slot_t g_io_realpath;

box_hook_slot_t g_io_mkstemp;
box_hook_slot_t g_io_mkostemp;
box_hook_slot_t g_io_mkstemps;
box_hook_slot_t g_io_mkostemps;
box_hook_slot_t g_io_mkdtemp;
box_hook_slot_t g_io_mktemp;
box_hook_slot_t g_io_mkstemp64;
box_hook_slot_t g_io_mkostemp64;
box_hook_slot_t g_io_mkstemps64;
box_hook_slot_t g_io_mkostemps64;

box_hook_slot_t g_io_mount;
box_hook_slot_t g_io_umount;
box_hook_slot_t g_io_umount2;
box_hook_slot_t g_io_chroot;
box_hook_slot_t g_io_acct;
box_hook_slot_t g_io_swapon;
box_hook_slot_t g_io_swapoff;
box_hook_slot_t g_io_quotactl;

box_hook_slot_t g_io_chdir;
box_hook_slot_t g_io_getcwd;
box_hook_slot_t g_io_getcwd_chk;

box_hook_slot_t g_io_getxattr;
box_hook_slot_t g_io_lgetxattr;
box_hook_slot_t g_io_setxattr;
box_hook_slot_t g_io_lsetxattr;
box_hook_slot_t g_io_listxattr;
box_hook_slot_t g_io_llistxattr;
box_hook_slot_t g_io_removexattr;
box_hook_slot_t g_io_lremovexattr;
box_hook_slot_t g_io_inotify_add_watch;
