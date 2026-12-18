#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "common/syscall_util.h"
#include "common/util.h"
#include "config/config.h"
#include "exec/exec.h"
#include "log.h"

// useLegacyPackaging=false 时原生库只在 APK 内，必须解包到真实路径才能预加载
// （AGP 按 STORED 写入，压缩条目放弃）。

// C: 旧实现用 constexpr char[] / constexpr size_t；C 里改用宏。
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
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8) | ((uint32_t)data[2] << 16) |
           ((uint32_t)data[3] << 24);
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
    if (!S_ISREG(info.st_mode) || info.st_size != (off_t)size) {
        return false;
    }
    return info.st_mtime >= apk_mtime;
}

// 名单来自 config/config.h：多列会被跳过，少列一定出事。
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

static bool extract_zip_entry(int apk, uint32_t local_offset, uint16_t method, uint32_t size,
                              const char *destination) {
    if (method != 0) {
        return false;  // 压缩条目需要 inflate，不支持
    }

    unsigned char header[30];
    if (!box_util_pread_exact(apk, header, sizeof(header), (off_t)local_offset)) {
        return false;
    }
    if (zip_u32(header) != 0x04034b50u) {
        return false;
    }
    const off_t data_offset = (off_t)local_offset + 30 + zip_u16(header + 26) +
                              zip_u16(header + 28);

    // 临时文件 + rename：目标 0500 不可写，直接 O_TRUNC 会 EACCES。
    char temporary[PATH_MAX];
    {
        box_fixed_buffer_t writer;
        box_fixed_buffer_init(&writer, temporary, sizeof(temporary));
        box_fixed_buffer_append(&writer, destination);
        box_fixed_buffer_append(&writer, ".new.");
        char number[16];
        box_util_format_decimal((int)getpid(), number, sizeof(number));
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
        if (!box_util_pread_exact(apk, buffer, chunk, data_offset + (off_t)copied)) {
            ok = false;
            break;
        }
        size_t written = 0;
        while (written < chunk) {
            const ssize_t count = write(out, buffer + written, chunk - written);
            if (count < 0 && errno == EINTR) {
                continue;
            }
            if (count <= 0) {
                ok = false;
                break;
            }
            written += (size_t)count;
        }
        if (!ok) {
            break;
        }
        copied += (uint32_t)chunk;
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
    size_t tail_length = (size_t)info.st_size;
    if (tail_length > sizeof(tail)) {
        tail_length = sizeof(tail);
    }
    if (!box_util_pread_exact(apk, tail, tail_length,
                              info.st_size - (off_t)tail_length)) {
        sys_close(apk);
        return false;
    }

    size_t eocd = (size_t)-1;
    for (size_t i = tail_length; i >= 22; --i) {
        if (zip_u32(tail + i - 22) == 0x06054b50u) {
            eocd = i - 22;
            break;
        }
    }
    if (eocd == (size_t)-1) {
        sys_close(apk);
        return false;
    }

    const unsigned long total = zip_u16(tail + eocd + 10);
    off_t cursor = (off_t)zip_u32(tail + eocd + 16);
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
                        const bool ready =
                                present || extract_zip_entry(apk, local_offset, method,
                                                             compressed, destination);
                        if (ready && strcmp(box_util_base_name(name),
                                            BOX_EXEC_SHIM_LIBRARY_NAME) == 0) {
                            has_shim = true;
                        }
                    }
                }
            }
        }

        cursor += (off_t)46 + name_length + extra_length + comment_length;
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
    while (length < (size_t)count && buffer[length] != ':' && buffer[length] != '\0') {
        ++length;
    }
    if (length == 0 || length + 1 > capacity) {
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
    if (name_length == 0 || name_length + 1 > capacity) {
        return false;
    }
    memcpy(out, name, name_length);
    out[name_length] = '\0';
    return true;
}

// <宿主私有目录>/files/.shim：注入的 LD_PRELOAD 指向它，必须是宿主真实路径。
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

    // 退回上一轮物化的旧版本：没有 shim 的访客进程会 exit 127。
    adopt_shim_dir(shim_root, out);
}

bool box_exec_is_shim_directory_path(const char *path, const box_exec_shim_paths_t *shim) {
    // C: 旧实现是 const ShimPaths&，空引用不可能存在；C 里指针可以为空，补一条防御性判断。
    if (path == NULL || shim == NULL || shim->directory[0] == '\0') {
        return false;
    }
    const size_t length = strlen(shim->directory);
    if (strncmp(path, shim->directory, length) != 0) {
        return false;
    }
    return path[length] == '\0' || path[length] == '/';
}
