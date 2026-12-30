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
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "crc/crc.h"

#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <unistd.h>

#include "common/syscall_util.h"
#include "hide/hide.h"
#include "hook/hook.h"
#include "log.h"

typedef ssize_t (*box_crc_read_fn_t)(int, void *, size_t);
typedef int (*box_crc_close_fn_t)(int);
typedef ssize_t (*box_crc_readv_fn_t)(int, const struct iovec *, int);
typedef ssize_t (*box_crc_pread64_fn_t)(int, void *, size_t, off64_t);
typedef ssize_t (*box_crc_pread_fn_t)(int, void *, size_t, off_t);
typedef ssize_t (*box_crc_preadv_fn_t)(int, const struct iovec *, int, off_t);
typedef ssize_t (*box_crc_preadv64_fn_t)(int, const struct iovec *, int, off64_t);
typedef ssize_t (*box_crc_process_vm_readv_fn_t)(pid_t, const struct iovec *, unsigned long,
                                                 const struct iovec *, unsigned long,
                                                 unsigned long);
typedef long (*box_crc_ptrace_fn_t)(int, pid_t, void *, void *);

static box_hook_slot_t g_read = BOX_HOOK_SLOT_INIT;
static box_hook_slot_t g_close = BOX_HOOK_SLOT_INIT;
static box_hook_slot_t g_readv = BOX_HOOK_SLOT_INIT;
static box_hook_slot_t g_pread64 = BOX_HOOK_SLOT_INIT;
static box_hook_slot_t g_pread = BOX_HOOK_SLOT_INIT;
static box_hook_slot_t g_preadv = BOX_HOOK_SLOT_INIT;
static box_hook_slot_t g_preadv64 = BOX_HOOK_SLOT_INIT;
static box_hook_slot_t g_process_vm_readv = BOX_HOOK_SLOT_INIT;
static box_hook_slot_t g_ptrace = BOX_HOOK_SLOT_INIT;

static _Atomic bool g_installed;

static size_t install_one(box_hook_installer_t *installer, const char *symbol,
                          dobby_dummy_func_t replacement, box_hook_slot_t *slot) {
    return box_hook_installer_hook(installer, symbol, replacement, slot, false) ? 1 : 0;
}

static bool every_module_has_container(void) {
    size_t count = box_crc_image_module_count();
    if (count == 0) {
        return false;
    }
    bool all_ready = true;
    for (size_t i = 0; i < count; ++i) {
        if (box_crc_image_container_active(i)) {
            continue;
        }
        box_crc_ensure_image_container(i);
        if (!box_crc_image_container_active(i)) {
            all_ready = false;
        }
    }
    return all_ready;
}

#define BOX_CRC_FD_UNKNOWN 0u
#define BOX_CRC_FD_OTHER 1u
#define BOX_CRC_FD_SELF_MEM 2u

#define BOX_CRC_FD_TABLE_SIZE 4096

static _Atomic uint8_t g_fd_state[BOX_CRC_FD_TABLE_SIZE];

static pid_t self_pid(void) {
    return (pid_t)syscall(__NR_getpid);
}

static bool path_is_self_mem(const char *path) {
    static const char g_proc_prefix[] = "/proc/";
    if (path == NULL || strncmp(path, g_proc_prefix, sizeof(g_proc_prefix) - 1) != 0) {
        return false;
    }
    const char *tail = strrchr(path, '/');
    if (tail == NULL || strcmp(tail, "/mem") != 0) {
        return false;
    }
    const char *cursor = path + sizeof(g_proc_prefix) - 1;
    if (strncmp(cursor, "self/", 5) == 0) {
        return true;
    }
    if (strncmp(cursor, "thread-self/", 12) == 0) {
        return true;
    }
    char *end = NULL;
    long pid = strtol(cursor, &end, 10);
    if (end == cursor || *end != '/') {
        return false;
    }
    return pid == (long)self_pid();
}

static bool classify_fd(int fd) {
    if (fd < 0) {
        return false;
    }
    char link[64];
    int written = snprintf(link, sizeof(link), "/proc/self/fd/%d", fd);
    if (written <= 0 || (size_t)written >= sizeof(link)) {
        return false;
    }
    char target[256];
    long n = syscall(__NR_readlinkat, AT_FDCWD, link, target, sizeof(target) - 1);
    if (n <= 0 || (size_t)n >= sizeof(target)) {
        return false;
    }
    target[n] = '\0';
    return path_is_self_mem(target);
}

static bool confirm_self_mem_fd(int fd) {
    if (fd < 0) {
        return false;
    }
    if (fd < BOX_CRC_FD_TABLE_SIZE &&
        atomic_load_explicit(&g_fd_state[fd], memory_order_relaxed) == BOX_CRC_FD_SELF_MEM) {
        return true;
    }
    bool mem = classify_fd(fd);
    if (fd < BOX_CRC_FD_TABLE_SIZE) {
        atomic_store_explicit(&g_fd_state[fd], (uint8_t)(mem ? BOX_CRC_FD_SELF_MEM : BOX_CRC_FD_OTHER),
                              memory_order_relaxed);
    }
    return mem;
}

static bool fd_may_be_self_mem(int fd) {
    if (fd < 0) {
        return false;
    }
    if (fd < BOX_CRC_FD_TABLE_SIZE) {
        const uint8_t state = atomic_load_explicit(&g_fd_state[fd], memory_order_relaxed);
        if (state == BOX_CRC_FD_SELF_MEM) {
            return true;
        }
        if (state == BOX_CRC_FD_OTHER) {
            return false;
        }
    }
    return confirm_self_mem_fd(fd);
}

static void on_fd_close(int fd) {
    if (fd < 0 || fd >= BOX_CRC_FD_TABLE_SIZE) {
        return;
    }
    atomic_store_explicit(&g_fd_state[fd], (uint8_t)BOX_CRC_FD_UNKNOWN, memory_order_relaxed);
}

static bool read_targets_image(int fd, size_t length, uintptr_t address) {
    if (!box_crc_touches_image(address, length)) {
        return false;
    }
    return confirm_self_mem_fd(fd);
}

static void sanitize_local_iovecs(const struct iovec *iov, int iovcnt, uintptr_t address,
                                  size_t length) {
    size_t remaining = length;
    uintptr_t cursor = address;
    for (int i = 0; i < iovcnt && remaining > 0; ++i) {
        if (iov[i].iov_base == NULL || iov[i].iov_len == 0) {
            continue;
        }
        size_t chunk = remaining;
        if (chunk > (size_t)iov[i].iov_len) {
            chunk = (size_t)iov[i].iov_len;
        }
        box_crc_sanitize_memory(cursor, iov[i].iov_base, chunk);
        cursor += chunk;
        remaining -= chunk;
    }
}

static void sanitize_current_offset(int fd, void *buffer, size_t length) {
    if (!fd_may_be_self_mem(fd)) {
        return;
    }
    long long position = (long long)syscall(__NR_lseek, fd, 0, SEEK_CUR);
    if (position < 0 || (unsigned long long)position < length) {
        return;
    }
    uintptr_t address = (uintptr_t)(position - (long long)length);
    if (!read_targets_image(fd, length, address)) {
        return;
    }
    box_crc_sanitize_memory(address, buffer, length);
}

static ssize_t hooked_read(int fd, void *buffer, size_t count) {
    box_crc_read_fn_t real = (box_crc_read_fn_t)box_hook_slot_get(&g_read);
    ssize_t n = real != NULL ? real(fd, buffer, count)
                             : (ssize_t)syscall(__NR_read, fd, buffer, count);
    if (n > 0) {
        sanitize_current_offset(fd, buffer, (size_t)n);
    }
    return n;
}

static ssize_t hooked_readv(int fd, const struct iovec *iov, int iovcnt) {
    box_crc_readv_fn_t real = (box_crc_readv_fn_t)box_hook_slot_get(&g_readv);
    ssize_t n = real != NULL ? real(fd, iov, iovcnt)
                             : (ssize_t)syscall(__NR_readv, fd, iov, iovcnt);
    if (n <= 0 || iov == NULL || iovcnt <= 0) {
        return n;
    }
    if (!fd_may_be_self_mem(fd)) {
        return n;
    }
    long long position = (long long)syscall(__NR_lseek, fd, 0, SEEK_CUR);
    if (position < 0 || (unsigned long long)position < (size_t)n) {
        return n;
    }
    uintptr_t address = (uintptr_t)(position - (long long)n);
    if (!read_targets_image(fd, (size_t)n, address)) {
        return n;
    }
    sanitize_local_iovecs(iov, iovcnt, address, (size_t)n);
    return n;
}

static int hooked_close(int fd) {
    box_crc_close_fn_t real = (box_crc_close_fn_t)box_hook_slot_get(&g_close);
    on_fd_close(fd);
    sys_fd_forget_owner(fd);
    return real != NULL ? real(fd) : sys_close(fd);
}

static void on_read_sink(int fd, void *buffer, size_t length) {
    if (!atomic_load_explicit(&g_installed, memory_order_acquire) || length == 0) {
        return;
    }
    sanitize_current_offset(fd, buffer, length);
}

static ssize_t hooked_pread64(int fd, void *buffer, size_t count, off64_t offset) {
    box_crc_pread64_fn_t real = (box_crc_pread64_fn_t)box_hook_slot_get(&g_pread64);
    ssize_t n = real != NULL ? real(fd, buffer, count, offset)
                             : (ssize_t)syscall(__NR_pread64, fd, buffer, count, offset);
    if (n > 0 && offset >= 0 &&
        read_targets_image(fd, (size_t)n, (uintptr_t)offset)) {
        box_crc_sanitize_memory((uintptr_t)offset, buffer, (size_t)n);
    }
    return n;
}

static ssize_t hooked_pread(int fd, void *buffer, size_t count, off_t offset) {
    box_crc_pread_fn_t real = (box_crc_pread_fn_t)box_hook_slot_get(&g_pread);
    ssize_t n = real != NULL ? real(fd, buffer, count, offset)
                             : (ssize_t)syscall(__NR_pread64, fd, buffer, count, offset);
    uintptr_t address = (uintptr_t)((uint64_t)offset);
    if (n > 0 && offset >= 0 && read_targets_image(fd, (size_t)n, address)) {
        box_crc_sanitize_memory(address, buffer, (size_t)n);
    }
    return n;
}

static ssize_t hooked_preadv64(int fd, const struct iovec *iov, int iovcnt, off64_t offset) {
    box_crc_preadv64_fn_t real = (box_crc_preadv64_fn_t)box_hook_slot_get(&g_preadv64);
    ssize_t n = real != NULL ? real(fd, iov, iovcnt, offset)
                             : (ssize_t)syscall(__NR_preadv, fd, iov, iovcnt, offset);
    uintptr_t address = (uintptr_t)offset;
    if (n > 0 && offset >= 0 && iov != NULL && iovcnt > 0 &&
        read_targets_image(fd, (size_t)n, address)) {
        sanitize_local_iovecs(iov, iovcnt, address, (size_t)n);
    }
    return n;
}

static ssize_t hooked_preadv(int fd, const struct iovec *iov, int iovcnt, off_t offset) {
    box_crc_preadv_fn_t real = (box_crc_preadv_fn_t)box_hook_slot_get(&g_preadv);
    ssize_t n = real != NULL ? real(fd, iov, iovcnt, offset)
                             : (ssize_t)syscall(__NR_preadv, fd, iov, iovcnt, offset);
    uintptr_t address = (uintptr_t)((uint64_t)offset);
    if (n > 0 && offset >= 0 && iov != NULL && iovcnt > 0 &&
        read_targets_image(fd, (size_t)n, address)) {
        sanitize_local_iovecs(iov, iovcnt, address, (size_t)n);
    }
    return n;
}

static ssize_t hooked_process_vm_readv(pid_t pid, const struct iovec *local,
                                       unsigned long local_count, const struct iovec *remote,
                                       unsigned long remote_count, unsigned long flags) {
    box_crc_process_vm_readv_fn_t real =
            (box_crc_process_vm_readv_fn_t)box_hook_slot_get(&g_process_vm_readv);
    ssize_t n = real != NULL
                        ? real(pid, local, local_count, remote, remote_count, flags)
                        : (ssize_t)syscall(__NR_process_vm_readv, pid, local, local_count,
                                           remote, remote_count, flags);
    if (n <= 0 || pid != self_pid() || local == NULL || remote == NULL) {
        return n;
    }

    size_t remaining = (size_t)n;
    size_t li = 0;
    size_t ri = 0;
    size_t local_offset = 0;
    size_t remote_offset = 0;
    while (remaining > 0) {
        while (li < local_count && local_offset >= local[li].iov_len) {
            ++li;
            local_offset = 0;
        }
        while (ri < remote_count && remote_offset >= remote[ri].iov_len) {
            ++ri;
            remote_offset = 0;
        }
        if (li >= local_count || ri >= remote_count) {
            break;
        }
        if (local[li].iov_base == NULL || remote[ri].iov_base == NULL) {
            break;
        }
        size_t chunk = remaining;
        const size_t local_left = (size_t)local[li].iov_len - local_offset;
        const size_t remote_left = (size_t)remote[ri].iov_len - remote_offset;
        if (chunk > local_left) {
            chunk = local_left;
        }
        if (chunk > remote_left) {
            chunk = remote_left;
        }
        if (chunk == 0) {
            break;
        }
        uint8_t *destination = (uint8_t *)local[li].iov_base + local_offset;
        uintptr_t source = (uintptr_t)remote[ri].iov_base + remote_offset;
        box_crc_sanitize_memory(source, destination, chunk);
        local_offset += chunk;
        remote_offset += chunk;
        remaining -= chunk;
    }
    return n;
}

static long raw_ptrace_peek(int request, pid_t pid, void *address) {
    long word = 0;
    long result = (long)syscall(__NR_ptrace, request, pid, address, &word);
    if (result != 0) {
        return -1;
    }
    return word;
}

static long hooked_ptrace(int request, pid_t pid, void *address, void *data) {
    box_crc_ptrace_fn_t real = (box_crc_ptrace_fn_t)box_hook_slot_get(&g_ptrace);
    bool peeking = request == PTRACE_PEEKDATA || request == PTRACE_PEEKTEXT;
    if (!peeking) {
        return real != NULL ? real(request, pid, address, data)
                            : (long)syscall(__NR_ptrace, request, pid, address, data);
    }

    int saved_errno = errno;
    errno = 0;
    long value = real != NULL ? real(request, pid, address, data)
                              : raw_ptrace_peek(request, pid, address);
    int call_errno = errno;
    if (value == -1 && call_errno != 0) {
        errno = call_errno;
        return -1;
    }
    errno = saved_errno;
    if (pid == self_pid()) {
        box_crc_sanitize_memory((uintptr_t)address, &value, sizeof(value));
    }
    return value;
}

void box_crc_install_memory_hooks(void) {
    if (atomic_load_explicit(&g_installed, memory_order_acquire)) {
        return;
    }
    if (box_crc_image_range_count() == 0) {
        LOGW("crc: no disk image ranges, memory hooks are not installed");
        return;
    }

    /* 容器全部就绪时内存侧不改写，安装 libc hook 只会暴露补丁。 */
    if (every_module_has_container()) {
        LOGI("crc: every module has an image container, memory hooks skipped");
        return;
    }

    box_hook_installer_t installer;
    box_hook_installer_init(&installer, "libc.so");
    if (!box_hook_installer_valid(&installer)) {
        LOGE("crc: libc hook installer unavailable");
        box_hook_installer_close(&installer);
        return;
    }

    size_t installed = 0;
    installed += install_one(&installer, "pread64", (dobby_dummy_func_t)&hooked_pread64,
                             &g_pread64);
    installed += install_one(&installer, "pread", (dobby_dummy_func_t)&hooked_pread,
                             &g_pread);
    installed += install_one(&installer, "preadv64", (dobby_dummy_func_t)&hooked_preadv64,
                             &g_preadv64);
    installed += install_one(&installer, "preadv", (dobby_dummy_func_t)&hooked_preadv,
                             &g_preadv);
    installed += install_one(&installer, "readv", (dobby_dummy_func_t)&hooked_readv,
                             &g_readv);
    installed += install_one(&installer, "process_vm_readv",
                             (dobby_dummy_func_t)&hooked_process_vm_readv,
                             &g_process_vm_readv);
    installed += install_one(&installer, "ptrace", (dobby_dummy_func_t)&hooked_ptrace,
                             &g_ptrace);

    if (box_hide_has_map_read_hook()) {
        box_hide_set_read_sink(&on_read_sink);
    } else {
        installed += install_one(&installer, "read", (dobby_dummy_func_t)&hooked_read,
                                 &g_read);
        LOGW("crc: hide read hook missing, installed own read hook");
    }

    if (box_hide_has_fd_close_hook()) {
        box_hide_set_fd_close_sink(&on_fd_close);
    } else {
        installed += install_one(&installer, "close", (dobby_dummy_func_t)&hooked_close,
                                 &g_close);
        LOGW("crc: hide close hook missing, installed own close hook");
    }

    atomic_store_explicit(&g_installed, true, memory_order_release);
    LOGI("crc: %zu memory-read hook(s) installed", installed);
    box_hook_installer_close(&installer);
}

bool box_crc_memory_hooks_installed(void) {
    return atomic_load_explicit(&g_installed, memory_order_acquire);
}
