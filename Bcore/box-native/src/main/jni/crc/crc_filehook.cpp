#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "crc_filehook.h"

#include <fcntl.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <atomic>
#include <cstdlib>
#include <cstring>

#include "crc_image.h"
#include "crc_snapshot.h"
#include "io/open_filter.h"
#include "log.h"
#include "syscall/syscall_hook.h"

namespace box::crc {
namespace {

std::atomic<bool> g_installed{false};

// 只读、不改文件内容的打开才值得重定向：
//   - O_WRONLY/O_RDWR（应用自己写文件）必须走真实路径；
//   - O_CREAT/O_TRUNC/O_EXCL 会改文件，绝对不能指向镜像；
//   - O_APPEND 无所谓，但同样按只读判断。
bool is_plain_read(int flags) {
    if ((flags & O_ACCMODE) != O_RDONLY) {
        return false;
    }
    if ((flags & (O_CREAT | O_TRUNC | O_EXCL)) != 0) {
        return false;
    }
    return true;
}

bool basename_is_module_name(const char *base) {
    const size_t count = image_module_count();
    for (size_t i = 0; i < count; ++i) {
        const ImageModule *module = image_module_at(i);
        if (module != nullptr && strcmp(module->name, base) == 0) {
            return true;
        }
    }
    return false;
}

// 检测方除了直接打开 maps 里的路径，还可能打开 /proc/<pid>/map_files/<a>-<b>
// 来读“这条映射背后的文件”；那里同样得换成镜像，否则内容比对会露。
bool is_proc_map_files_path(const char *path) {
    const char *tail = strstr(path, "/map_files/");
    return tail != nullptr && tail[11] != '\0';
}

// 返回命中的模块下标；SIZE_MAX 表示不是目标模块。
size_t match_module(const char *path, int flags) {
    if (path == nullptr || path[0] != '/' || !is_plain_read(flags)) {
        return SIZE_MAX;
    }

    const bool via_map_files = strncmp(path, "/proc/", 6) == 0 && is_proc_map_files_path(path);
    // 其余 /proc 下的读取（maps、fd 等）必须保持真实内容，否则检测方的
    // map_files 一致性检查会直接发现异常。
    if (strncmp(path, "/proc/", 6) == 0 && !via_map_files) {
        return SIZE_MAX;
    }

    if (!via_map_files) {
        // 先按 basename 预筛：进程里绝大多数 open 与目标模块无关，这样每次只需要
        // 几次短 strcmp，不必对每个模块路径做一遍 strlen + 前缀比较。
        const char *slash = strrchr(path, '/');
        const char *base = slash != nullptr ? slash + 1 : path;
        if (!basename_is_module_name(base)) {
            return SIZE_MAX;
        }

        const size_t direct = find_image_module(path);
        if (direct != SIZE_MAX) {
            return direct;
        }
    }

    // 同一文件可能以不同路径出现（/system/lib64/libc.so 与 /apex/... 互为
    // 符号链接或 bind mount），用 dev/ino 认身份。map_files 的 basename 是
    // "<start>-<end>"，也只能靠身份识别。
    struct stat st {};
    if (::syscall(__NR_newfstatat, AT_FDCWD, path, &st, 0) != 0) {
        return SIZE_MAX;
    }
    return find_image_module_by_identity(static_cast<uint64_t>(st.st_dev),
                                         static_cast<uint64_t>(st.st_ino));
}

// raw svc 层：应用 so 里的 `svc #0` 在 openat 之前被 Dobby 拦下，
// 这里把 x1（path 指针）换成镜像文件路径。svc 紧随回调执行，路径字符串
// 由 crc_snapshot 保证长期有效且不再改写。
void on_svc_openat(void *site, DobbyRegisterContext *context) {
    (void)site;
    if (context == nullptr) {
        return;
    }
    if (static_cast<int>(context->general.regs.x8) != static_cast<int>(__NR_openat)) {
        return;
    }

    const auto *path = reinterpret_cast<const char *>(context->general.regs.x1);
    const int flags = static_cast<int>(context->general.regs.x2);
    const size_t module = match_module(path, flags);
    if (module == SIZE_MAX) {
        return;
    }

    const char *image = refresh_image_file(module);
    if (image == nullptr) {
        return;
    }

    context->general.regs.x1 = reinterpret_cast<uint64_t>(image);
    LOGD("crc: raw openat(%s) -> %s", path, image);
}

// libc 层：open/openat/open2/openat2/fopen/freopen/creat 的最终路径。
const char *on_open_path(const char *path, int flags) {
    const size_t module = match_module(path, flags);
    if (module == SIZE_MAX) {
        return nullptr;
    }
    const char *image = refresh_image_file(module);
    if (image != nullptr) {
        LOGD("crc: open(%s) -> %s", path, image);
    }
    return image;
}

}  // namespace

bool file_redirect_enabled() {
    const char *value = getenv("BOX_CRC_FILE_REDIRECT");
    return !(value != nullptr && strcmp(value, "0") == 0);
}

void install_file_hooks() {
    if (g_installed.load(std::memory_order_acquire)) {
        return;
    }
    if (!file_redirect_enabled()) {
        LOGI("crc: file redirect disabled by BOX_CRC_FILE_REDIRECT=0");
        return;
    }
    if (image_module_count() == 0) {
        LOGW("crc: no target module indexed, file redirect stays disabled");
        return;
    }

    // 先把镜像容器建好（此时不填内容）：真正的内容在第一次命中时按当时的内存
    // 重建，避免为没人读的模块白复制一份。
    prepare_image_files();
    if (ready_image_file_count() == 0) {
        LOGW("crc: unable to create any module image file, file redirect stays disabled");
        return;
    }

    // 1. raw svc 层。观察者要在应用 so 被 dlopen 之前注册，loader_watch 之后
    //    扫描到它们时才会把 openat 站点 instrument 起来。
    const bool svc_ready =
        box::syscall_hook::register_svc_observer(static_cast<int>(__NR_openat), &on_svc_openat);

    // 2. libc 层。
    box::io::set_open_path_filter(&on_open_path);

    g_installed.store(true, std::memory_order_release);
    LOGI("crc: file redirect installed (%zu module image file(s), raw svc=%s)",
         ready_image_file_count(), svc_ready ? "on" : "off");
}

bool file_hooks_installed() {
    return g_installed.load(std::memory_order_acquire);
}

}  // namespace box::crc
