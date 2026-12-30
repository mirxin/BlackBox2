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
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include "common/syscall_util.h"
#include "common/util.h"
#include "config/config.h"
#include "exec/exec.h"
#include "log.h"

#define BOX_EXEC_SHIM_LIBRARY_NAME "libvmpreload.so"
#define BOX_EXEC_APK_ENTRY_MARKER "!/"
#define BOX_EXEC_ZIP_NAME_CAPACITY 512
#define BOX_EXEC_ZIP_CHUNK_SIZE 4096
#define BOX_EXEC_ZIP_TAIL_CAPACITY 65557

static const char *const g_abi_directories[] = {
        "arm64",
        "arm64-v8a",
        "x86_64",
        "x86",
};

static uint16_t zip_u16(const unsigned char *data) {
    return (uint16_t)(data[0] | (data[1] << 8));
}

static uint32_t zip_u32(const unsigned char *data) {
    return (uint32_t) data[0] | ((uint32_t) data[1] << 8) | ((uint32_t) data[2] << 16) |
           ((uint32_t) data[3] << 24);
}

static bool package_is_valid(const char *name, size_t length) {
    if (length == 0 || length >= 256 || name[0] == '.') {
        return false;
    }
    bool last_dot = false;
    for (size_t i = 0; i < length; ++i) {
        const unsigned char value = (unsigned char) name[i];
        const bool allowed = (value >= 'a' && value <= 'z') || (value >= 'A' && value <= 'Z') ||
                             (value >= '0' && value <= '9') || value == '_' || value == '.' ||
                             value == '-';
        if (!allowed) {
            return false;
        }
        if (value == '.') {
            if (last_dot) {
                return false;
            }
            last_dot = true;
        } else {
            last_dot = false;
        }
    }
    return !last_dot;
}

static bool join_path(char *out, size_t capacity, const char *directory, const char *name) {
    box_fixed_buffer_t writer;
    box_fixed_buffer_init(&writer, out, capacity);
    box_fixed_buffer_append(&writer, directory);
    box_fixed_buffer_append_char(&writer, '/');
    box_fixed_buffer_append(&writer, name);
    return writer.ok;
}

static bool file_is_current(const char *path, uint32_t size, time_t apk_mtime) {
    struct stat info;
    memset(&info, 0, sizeof(info));
    if (sys_fstatat(AT_FDCWD, path, &info, 0) != 0) {
        return false;
    }
    if (!S_ISREG(info.st_mode) || info.st_size != (off_t) size) {
        return false;
    }
    return info.st_mtime >= apk_mtime;
}

static bool zip_entry_is_shim_library(const char *name, size_t length) {
    const size_t count = box_config_shim_library_count();
    for (size_t index = 0; index < count; ++index) {
        const char *library = box_config_shim_library_at(index);
        if (library == NULL) {
            continue;
        }
        const size_t library_length = strlen(library);
        if (length > library_length && name[length - library_length - 1] == '/' &&
            memcmp(name + length - library_length, library, library_length) == 0) {
            return true;
        }
    }
    return false;
}

static bool write_all(int fd, const unsigned char *data, size_t count) {
    size_t written = 0;
    while (written < count) {
        const long result = syscall(SYS_write, fd, data + written, count - written);
        if (result < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (result == 0) {
            return false;
        }
        written += (size_t) result;
    }
    return true;
}

static bool extract_zip_entry(int apk, uint32_t local_offset, uint16_t method, uint32_t size,
                              const char *destination) {
    if (method != 0 || size == 0) {
        return false;
    }

    unsigned char header[30];
    if (!box_util_pread_exact(apk, header, sizeof(header), (off_t) local_offset)) {
        return false;
    }
    if (zip_u32(header) != 0x04034b50u || zip_u16(header + 8) != 0) {
        return false;
    }
    const uint64_t extra_offset = 30u + (uint64_t) zip_u16(header + 26) +
                                  (uint64_t) zip_u16(header + 28);
    if (extra_offset > (uint64_t) INT64_MAX - (uint64_t) local_offset) {
        return false;
    }
    const off_t data_offset = (off_t) local_offset + (off_t) extra_offset;
    if ((uint64_t) size > (uint64_t) INT64_MAX - (uint64_t) data_offset) {
        return false;
    }

    char temporary[PATH_MAX];
    {
        box_fixed_buffer_t writer;
        box_fixed_buffer_init(&writer, temporary, sizeof(temporary));
        box_fixed_buffer_append(&writer, destination);
        box_fixed_buffer_append(&writer, ".new.");
        char number[16];
        box_util_format_decimal((int) syscall(SYS_getpid), number, sizeof(number));
        box_fixed_buffer_append(&writer, number);
        if (!writer.ok) {
            return false;
        }
    }
    sys_unlink(temporary);

    const int out = sys_open(temporary, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0700);
    if (out < 0) {
        return false;
    }

    static unsigned char buffer[BOX_EXEC_ZIP_CHUNK_SIZE];
    uint32_t copied = 0;
    bool ok = true;
    while (copied < size) {
        size_t chunk = size - copied;
        if (chunk > sizeof(buffer)) {
            chunk = sizeof(buffer);
        }
        if (!box_util_pread_exact(apk, buffer, chunk, data_offset + (off_t) copied) ||
            !write_all(out, buffer, chunk)) {
            ok = false;
            break;
        }
        copied += (uint32_t) chunk;
    }

    sys_close(out);
    if (!ok) {
        sys_unlink(temporary);
        return false;
    }
    sys_chmod(temporary, 0500);
    if (sys_renameat(AT_FDCWD, temporary, AT_FDCWD, destination) != 0) {
        sys_unlink(temporary);
        return false;
    }
    return true;
}

static bool materialize_shim(const char *apk_path, const char *shim_dir) {
    if (sys_mkdir(shim_dir, 0700) != 0 && errno != EEXIST) {
        return false;
    }

    const int apk = sys_open(apk_path, O_RDONLY | O_CLOEXEC, 0);
    if (apk < 0) {
        return false;
    }

    struct stat info;
    memset(&info, 0, sizeof(info));
    if (sys_fstatat(AT_FDCWD, apk_path, &info, 0) != 0 || info.st_size <= 22) {
        sys_close(apk);
        return false;
    }

    static unsigned char tail[BOX_EXEC_ZIP_TAIL_CAPACITY];
    size_t tail_length = (size_t) info.st_size;
    if (tail_length > sizeof(tail)) {
        tail_length = sizeof(tail);
    }
    if (!box_util_pread_exact(apk, tail, tail_length, info.st_size - (off_t) tail_length)) {
        sys_close(apk);
        return false;
    }

    size_t eocd = (size_t) -1;
    for (size_t i = tail_length; i >= 22; --i) {
        if (zip_u32(tail + i - 22) == 0x06054b50u) {
            eocd = i - 22;
            break;
        }
    }
    if (eocd == (size_t) -1) {
        sys_close(apk);
        return false;
    }

    const unsigned long total = zip_u16(tail + eocd + 10);
    off_t cursor = (off_t) zip_u32(tail + eocd + 16);
    bool has_shim = false;

    for (unsigned long index = 0; index < total; ++index) {
        unsigned char header[46];
        if (!box_util_pread_exact(apk, header, sizeof(header), cursor)) {
            break;
        }
        if (zip_u32(header) != 0x02014b50u) {
            break;
        }

        const uint16_t method = zip_u16(header + 10);
        const uint32_t compressed = zip_u32(header + 20);
        const uint32_t uncompressed = zip_u32(header + 24);
        const uint16_t name_length = zip_u16(header + 28);
        const uint16_t extra_length = zip_u16(header + 30);
        const uint16_t comment_length = zip_u16(header + 32);
        const uint32_t local_offset = zip_u32(header + 42);

        if (name_length > 0 && name_length < BOX_EXEC_ZIP_NAME_CAPACITY) {
            char name[BOX_EXEC_ZIP_NAME_CAPACITY];
            if (box_util_pread_exact(apk, name, name_length, cursor + 46)) {
                name[name_length] = '\0';
                if (zip_entry_is_shim_library(name, name_length)) {
                    char destination[PATH_MAX];
                    if (join_path(destination, sizeof(destination), shim_dir,
                                  box_util_base_name(name))) {
                        const bool present =
                                file_is_current(destination, uncompressed, info.st_mtime);
                        const bool stored_ok =
                                method == 0 && compressed == uncompressed && uncompressed != 0;
                        const bool ready =
                                present || (stored_ok &&
                                            extract_zip_entry(apk, local_offset, method,
                                                              uncompressed, destination));
                        if (ready && strcmp(box_util_base_name(name),
                                            BOX_EXEC_SHIM_LIBRARY_NAME) == 0) {
                            has_shim = true;
                        }
                    }
                }
            }
        }

        cursor += (off_t) 46 + name_length + extra_length + comment_length;
    }

    sys_close(apk);
    return has_shim;
}

static bool adopt_shim_dir(const char *directory, box_exec_shim_paths_t *out) {
    char path[PATH_MAX];
    if (!join_path(path, sizeof(path), directory, BOX_EXEC_SHIM_LIBRARY_NAME)) {
        return false;
    }

    const int fd = sys_open(path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) {
        return false;
    }
    sys_close(fd);

    const size_t directory_length = strlen(directory);
    const size_t path_length = strlen(path);
    if (directory_length + 1 > sizeof(out->directory) ||
        path_length + 1 > sizeof(out->library)) {
        return false;
    }
    memcpy(out->directory, directory, directory_length + 1);
    memcpy(out->library, path, path_length + 1);
    return true;
}

static bool current_package_name(char *out, size_t capacity) {
    const int fd = sys_open("/proc/self/cmdline", O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) {
        return false;
    }
    char buffer[256];
    ssize_t count;
    do {
        count = sys_read(fd, buffer, sizeof(buffer) - 1);
    } while (count < 0 && errno == EINTR);
    sys_close(fd);
    if (count <= 0) {
        return false;
    }
    buffer[count] = '\0';

    size_t length = 0;
    while (length < (size_t) count && buffer[length] != ':' && buffer[length] != '\0') {
        ++length;
    }
    if (!package_is_valid(buffer, length) || length + 1 > capacity) {
        return false;
    }
    memcpy(out, buffer, length);
    out[length] = '\0';
    return true;
}

static bool package_from_apk_path(const char *apk_path, char *out, size_t capacity) {
    const char *slash = strrchr(apk_path, '/');
    if (slash == NULL) {
        return false;
    }
    char directory[PATH_MAX];
    const size_t length = (size_t)(slash - apk_path);
    if (length + 1 > sizeof(directory)) {
        return false;
    }
    memcpy(directory, apk_path, length);
    directory[length] = '\0';

    const char *name = box_util_base_name(directory);
    const char *dash = strrchr(name, '-');
    const size_t name_length = dash != NULL ? (size_t)(dash - name) : strlen(name);
    if (!package_is_valid(name, name_length) || name_length + 1 > capacity) {
        return false;
    }
    memcpy(out, name, name_length);
    out[name_length] = '\0';
    return true;
}

static bool resolve_shim_root(char *out, size_t capacity, const char *apk_path) {
    char package[256];
    if (!current_package_name(package, sizeof(package)) &&
        !package_from_apk_path(apk_path, package, sizeof(package))) {
        return false;
    }

    box_fixed_buffer_t writer;
    box_fixed_buffer_init(&writer, out, capacity);
    box_fixed_buffer_append(&writer, "/data/data/");
    box_fixed_buffer_append(&writer, package);
    if (!box_fixed_buffer_append(&writer, "/files")) {
        return false;
    }
    if (sys_mkdir(out, 0700) != 0 && errno != EEXIST) {
        return false;
    }
    return box_fixed_buffer_append(&writer, "/.shim");
}

void box_exec_resolve_guest_shim(const char *self_path, box_exec_shim_paths_t *out) {
    if (self_path == NULL || out == NULL) {
        return;
    }
    out->library[0] = '\0';
    out->directory[0] = '\0';

    const char *slash = strrchr(self_path, '/');
    if (slash != NULL) {
        char directory[PATH_MAX];
        const size_t length = (size_t)(slash - self_path);
        if (length + 1 <= sizeof(directory)) {
            memcpy(directory, self_path, length);
            directory[length] = '\0';
            if (adopt_shim_dir(directory, out)) {
                return;
            }
        }
    }

    const char *marker = strstr(self_path, BOX_EXEC_APK_ENTRY_MARKER);
    if (marker == NULL) {
        return;
    }

    const size_t apk_length = (size_t)(marker - self_path);
    char apk_path[PATH_MAX];
    if (apk_length + 1 > sizeof(apk_path)) {
        return;
    }
    memcpy(apk_path, self_path, apk_length);
    apk_path[apk_length] = '\0';

    const char *apk_slash = strrchr(apk_path, '/');
    if (apk_slash != NULL) {
        char apk_directory[PATH_MAX];
        const size_t length = (size_t)(apk_slash - apk_path);
        if (length + 1 <= sizeof(apk_directory)) {
            memcpy(apk_directory, apk_path, length);
            apk_directory[length] = '\0';
            for (size_t i = 0; i < sizeof(g_abi_directories) / sizeof(g_abi_directories[0]); ++i) {
                char candidate[PATH_MAX];
                box_fixed_buffer_t writer;
                box_fixed_buffer_init(&writer, candidate, sizeof(candidate));
                box_fixed_buffer_append(&writer, apk_directory);
                box_fixed_buffer_append(&writer, "/lib/");
                box_fixed_buffer_append(&writer, g_abi_directories[i]);
                if (writer.ok && adopt_shim_dir(candidate, out)) {
                    return;
                }
            }
        }
    }

    char shim_root[PATH_MAX];
    if (!resolve_shim_root(shim_root, sizeof(shim_root), apk_path)) {
        return;
    }
    if (materialize_shim(apk_path, shim_root) && adopt_shim_dir(shim_root, out)) {
        return;
    }

    adopt_shim_dir(shim_root, out);
}

bool box_exec_is_shim_directory_path(const char *path, const box_exec_shim_paths_t *shim) {
    if (path == NULL || shim == NULL || shim->directory[0] == '\0') {
        return false;
    }
    const size_t length = strlen(shim->directory);
    if (strncmp(path, shim->directory, length) != 0) {
        return false;
    }
    return path[length] == '\0' || path[length] == '/';
}
