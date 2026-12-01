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
namespace box {
namespace {

constexpr char kShimLibraryName[] = "libvmpreload.so";
constexpr char kApkEntryMarker[] = "!/";
constexpr size_t kZipNameCapacity = 512;
constexpr size_t kZipChunkSize = 4096;
constexpr size_t kZipTailCapacity = 65557;

const char *const kAbiDirectories[] = {
        "arm64",
        "arm64-v8a",
        "x86_64",
        "x86",
};

uint16_t zip_u16(const unsigned char *data) {
    return static_cast<uint16_t>(data[0] | (data[1] << 8));
}

uint32_t zip_u32(const unsigned char *data) {
    return static_cast<uint32_t>(data[0]) | (static_cast<uint32_t>(data[1]) << 8) |
           (static_cast<uint32_t>(data[2]) << 16) | (static_cast<uint32_t>(data[3]) << 24);
}

bool join_path(char *out, size_t capacity, const char *directory, const char *name) {
    FixedBuffer writer{out, capacity};
    writer.append(directory);
    writer.append_char('/');
    writer.append(name);
    return writer.ok;
}

bool file_is_current(const char *path, uint32_t size, time_t apk_mtime) {
    struct stat info {};
    if (sys_fstatat(AT_FDCWD, path, &info, 0) != 0) {
        return false;
    }
    if (!S_ISREG(info.st_mode) || info.st_size != static_cast<off_t>(size)) {
        return false;
    }
    return info.st_mtime >= apk_mtime;
}

// 名单来自 config/config.h：多列会被跳过，少列一定出事。
bool zip_entry_is_shim_library(const char *name, size_t length) {
    const size_t count = Config::shim_library_count();
    for (size_t index = 0; index < count; ++index) {
        const char *library = Config::shim_library_at(index);
        if (library == nullptr) {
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

bool extract_zip_entry(int apk, uint32_t local_offset, uint16_t method, uint32_t size,
                       const char *destination) {
    if (method != 0) {
        return false;  // 压缩条目需要 inflate，不支持
    }

    unsigned char header[30];
    if (!Util::pread_exact(apk, header, sizeof(header), static_cast<off_t>(local_offset))) {
        return false;
    }
    if (zip_u32(header) != 0x04034b50u) {
        return false;
    }
    const off_t data_offset = static_cast<off_t>(local_offset) + 30 + zip_u16(header + 26) +
                              zip_u16(header + 28);

    // 临时文件 + rename：目标 0500 不可写，直接 O_TRUNC 会 EACCES。
    char temporary[PATH_MAX];
    {
        FixedBuffer writer{temporary, sizeof(temporary)};
        writer.append(destination);
        writer.append(".new.");
        char number[16];
        Util::format_decimal(getpid(), number, sizeof(number));
        writer.append(number);
        if (!writer.ok) {
            return false;
        }
    }
    sys_unlink(temporary);

    const int out = sys_open(temporary, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0700);
    if (out < 0) {
        return false;
    }

    static unsigned char buffer[kZipChunkSize];
    uint32_t copied = 0;
    bool ok = true;
    while (copied < size) {
        size_t chunk = size - copied;
        if (chunk > sizeof(buffer)) {
            chunk = sizeof(buffer);
        }
        if (!Util::pread_exact(apk, buffer, chunk, data_offset + static_cast<off_t>(copied))) {
            ok = false;
            break;
        }
        size_t written = 0;
        while (written < chunk) {
            const ssize_t count = write(out, buffer + written, chunk - written);
            if (count <= 0) {
                ok = false;
                break;
            }
            written += static_cast<size_t>(count);
        }
        if (!ok) {
            break;
        }
        copied += static_cast<uint32_t>(chunk);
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

bool materialize_shim(const char *apk_path, const char *shim_dir) {
    if (sys_mkdir(shim_dir, 0700) != 0 && errno != EEXIST) {
        return false;
    }

    const int apk = sys_open(apk_path, O_RDONLY | O_CLOEXEC, 0);
    if (apk < 0) {
        return false;
    }

    struct stat info {};
    if (sys_fstatat(AT_FDCWD, apk_path, &info, 0) != 0 || info.st_size <= 22) {
        sys_close(apk);
        return false;
    }

    static unsigned char tail[kZipTailCapacity];
    size_t tail_length = static_cast<size_t>(info.st_size);
    if (tail_length > sizeof(tail)) {
        tail_length = sizeof(tail);
    }
    if (!Util::pread_exact(apk, tail, tail_length,
                           info.st_size - static_cast<off_t>(tail_length))) {
        sys_close(apk);
        return false;
    }

    size_t eocd = static_cast<size_t>(-1);
    for (size_t i = tail_length; i >= 22; --i) {
        if (zip_u32(tail + i - 22) == 0x06054b50u) {
            eocd = i - 22;
            break;
        }
    }
    if (eocd == static_cast<size_t>(-1)) {
        sys_close(apk);
        return false;
    }

    const unsigned long total = zip_u16(tail + eocd + 10);
    off_t cursor = static_cast<off_t>(zip_u32(tail + eocd + 16));
    bool has_shim = false;

    for (unsigned long index = 0; index < total; ++index) {
        unsigned char header[46];
        if (!Util::pread_exact(apk, header, sizeof(header), cursor)) {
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

        if (name_length > 0 && name_length < kZipNameCapacity) {
            char name[kZipNameCapacity];
            if (Util::pread_exact(apk, name, name_length, cursor + 46)) {
                name[name_length] = '\0';
                if (zip_entry_is_shim_library(name, name_length)) {
                    char destination[PATH_MAX];
                    if (join_path(destination, sizeof(destination), shim_dir,
                                  Util::base_name(name))) {
                        const bool present =
                                file_is_current(destination, uncompressed, info.st_mtime);
                        const bool ready =
                                present || extract_zip_entry(apk, local_offset, method,
                                                             compressed, destination);
                        if (ready && strcmp(Util::base_name(name), kShimLibraryName) == 0) {
                            has_shim = true;
                        }
                    }
                }
            }
        }

        cursor += static_cast<off_t>(46) + name_length + extra_length + comment_length;
    }

    sys_close(apk);
    return has_shim;
}

bool adopt_shim_dir(const char *directory, Exec::ShimPaths *out) {
    char path[PATH_MAX];
    if (!join_path(path, sizeof(path), directory, kShimLibraryName)) {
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

bool current_package_name(char *out, size_t capacity) {
    const int fd = sys_open("/proc/self/cmdline", O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) {
        return false;
    }
    char buffer[256];
    const ssize_t count = sys_read(fd, buffer, sizeof(buffer) - 1);
    sys_close(fd);
    if (count <= 0) {
        return false;
    }
    buffer[count] = '\0';

    size_t length = 0;
    while (length < static_cast<size_t>(count) && buffer[length] != ':' &&
           buffer[length] != '\0') {
        ++length;
    }
    if (length == 0 || length + 1 > capacity) {
        return false;
    }
    memcpy(out, buffer, length);
    out[length] = '\0';
    return true;
}

bool package_from_apk_path(const char *apk_path, char *out, size_t capacity) {
    const char *slash = strrchr(apk_path, '/');
    if (slash == nullptr) {
        return false;
    }
    char directory[PATH_MAX];
    const size_t length = static_cast<size_t>(slash - apk_path);
    if (length + 1 > sizeof(directory)) {
        return false;
    }
    memcpy(directory, apk_path, length);
    directory[length] = '\0';

    const char *name = Util::base_name(directory);
    const char *dash = strrchr(name, '-');
    const size_t name_length = dash != nullptr ? static_cast<size_t>(dash - name) : strlen(name);
    if (name_length == 0 || name_length + 1 > capacity) {
        return false;
    }
    memcpy(out, name, name_length);
    out[name_length] = '\0';
    return true;
}

// <宿主私有目录>/files/.shim：注入的 LD_PRELOAD 指向它，必须是宿主真实路径。
bool resolve_shim_root(char *out, size_t capacity, const char *apk_path) {
    char package[256];
    if (!current_package_name(package, sizeof(package)) &&
        !package_from_apk_path(apk_path, package, sizeof(package))) {
        return false;
    }

    FixedBuffer writer{out, capacity};
    writer.append("/data/data/");
    writer.append(package);
    if (!writer.append("/files")) {
        return false;
    }
    if (sys_mkdir(out, 0700) != 0 && errno != EEXIST) {
        return false;
    }
    return writer.append("/.shim");
}

}  // namespace

void Exec::resolve_guest_shim(const char *self_path, ShimPaths *out) {
    if (self_path == nullptr || out == nullptr) {
        return;
    }
    out->library[0] = '\0';
    out->directory[0] = '\0';

    const char *slash = strrchr(self_path, '/');
    if (slash != nullptr) {
        char directory[PATH_MAX];
        const size_t length = static_cast<size_t>(slash - self_path);
        if (length + 1 <= sizeof(directory)) {
            memcpy(directory, self_path, length);
            directory[length] = '\0';
            if (adopt_shim_dir(directory, out)) {
                return;
            }
        }
    }

    const char *marker = strstr(self_path, kApkEntryMarker);
    if (marker == nullptr) {
        return;
    }

    const size_t apk_length = static_cast<size_t>(marker - self_path);
    char apk_path[PATH_MAX];
    if (apk_length + 1 > sizeof(apk_path)) {
        return;
    }
    memcpy(apk_path, self_path, apk_length);
    apk_path[apk_length] = '\0';

    const char *apk_slash = strrchr(apk_path, '/');
    if (apk_slash != nullptr) {
        char apk_directory[PATH_MAX];
        const size_t length = static_cast<size_t>(apk_slash - apk_path);
        if (length + 1 <= sizeof(apk_directory)) {
            memcpy(apk_directory, apk_path, length);
            apk_directory[length] = '\0';
            for (size_t i = 0; i < sizeof(kAbiDirectories) / sizeof(kAbiDirectories[0]); ++i) {
                char candidate[PATH_MAX];
                FixedBuffer writer{candidate, sizeof(candidate)};
                writer.append(apk_directory);
                writer.append("/lib/");
                writer.append(kAbiDirectories[i]);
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

bool Exec::is_shim_directory_path(const char *path, const ShimPaths &shim) {
    if (path == nullptr || shim.directory[0] == '\0') {
        return false;
    }
    const size_t length = strlen(shim.directory);
    if (strncmp(path, shim.directory, length) != 0) {
        return false;
    }
    return path[length] == '\0' || path[length] == '/';
}

}  // namespace box
