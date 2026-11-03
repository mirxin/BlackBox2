#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "crc_filehook.h"

#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstdio>
#include <cstring>

#include "crc_image.h"
#include "crc_snapshot.h"
#include "crc_svcbridge.h"
#include "crc_viewhook.h"
#include "io/open_filter.h"
#include "log.h"
#include "syscall/syscall_hook.h"

namespace box::crc {
namespace {

std::atomic<bool> g_installed{false};

// 前几次命中用 LOGI 打出来：验证“观察者确实被触发、镜像路径确实可用”。
// 之后退回 LOGD，避免刷日志。
std::atomic<int> g_hit_logs{0};
constexpr int kHitLogLimit = 8;

void log_redirect(const char *source, const char *path, const char *image) {
    if (g_hit_logs.fetch_add(1, std::memory_order_relaxed) < kHitLogLimit) {
        LOGI("crc: %s(%s) -> %s", source, path, image);
    } else {
        LOGD("crc: %s(%s) -> %s", source, path, image);
    }
}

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
    // 这是进程里每一次 open 都要走的判断，所以刻意不做 strlen(base)：那是一次
    // 与模块名无关的全串扫描。image_module_name_matches 内部先比首字符，绝大多数
    // 路径在第一个字符上就被排除，之后才轮到 strcmp（它在第一个不同的字节处就
    // 返回）。整轮扫描在一次读者护栏内完成，不会读到发布中途的混合视图。
    return image_module_name_matches(base);
}

// 检测方除了直接打开 maps 里的路径，还可能打开 /proc/<pid>/map_files/<a>-<b>
// 来读“这条映射背后的文件”；那里同样得换成镜像，否则内容比对会露。
bool is_proc_map_files_path(const char *path) {
    const char *tail = strstr(path, "/map_files/");
    return tail != nullptr && tail[11] != '\0';
}

// openat(dirfd, "libc.so", O_RDONLY) 这种相对路径：先按 dirfd 反查目录，
// 再拼成绝对路径后走同一套判定。
//
// 检测方目前传的是绝对路径，但 dirfd 形式是 openat 的原生用法，随手就能写出来；
// 这里用 raw syscall 读链接，避免再被自己的 readlink hook 绕一圈。
const char *resolve_relative_path(int dirfd, const char *path, char *buffer, size_t size) {
    if (dirfd == AT_FDCWD || buffer == nullptr || size < 2) {
        return nullptr;
    }

    char link[64];
    const int length = snprintf(link, sizeof(link), "/proc/self/fd/%d", dirfd);
    if (length <= 0 || static_cast<size_t>(length) >= sizeof(link)) {
        return nullptr;
    }

    const long count = ::syscall(__NR_readlinkat, AT_FDCWD, link, buffer,
                                 static_cast<long>(size - 1));
    if (count <= 0) {
        return nullptr;
    }
    buffer[count] = '\0';

    // 已删除的目录会带上 " (deleted)" 后缀。
    const char *deleted = strstr(buffer, " (deleted)");
    if (deleted != nullptr) {
        buffer[deleted - buffer] = '\0';
    }

    const size_t base = strlen(buffer);
    if (base == 0 || buffer[0] != '/') {
        return nullptr;
    }

    // 目录可能已经以 '/' 结尾。
    if (buffer[base - 1] == '/') {
        if (base + strlen(path) + 1 > size) {
            return nullptr;
        }
        snprintf(buffer + base, size - base, "%s", path);
    } else {
        if (base + 1 + strlen(path) + 1 > size) {
            return nullptr;
        }
        snprintf(buffer + base, size - base, "/%s", path);
    }
    return buffer;
}

// 返回命中的模块下标；SIZE_MAX 表示不是目标模块。
size_t match_module(int dirfd, const char *path, int flags) {
    if (path == nullptr || path[0] == '\0' || !is_plain_read(flags)) {
        return SIZE_MAX;
    }

    char resolved[PATH_MAX];
    if (path[0] != '/') {
        const char *absolute =
            resolve_relative_path(dirfd, path, resolved, sizeof(resolved));
        if (absolute == nullptr) {
            return SIZE_MAX;
        }
        path = absolute;
    }

    const bool under_proc = strncmp(path, "/proc/", 6) == 0;
    const bool via_map_files = under_proc && is_proc_map_files_path(path);
    // 其余 /proc 下的读取（maps、fd 等）必须保持真实内容，否则检测方的
    // map_files 一致性检查会直接发现异常。
    if (under_proc && !via_map_files) {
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

    const int dirfd = static_cast<int>(context->general.regs.x0);
    const auto *path = reinterpret_cast<const char *>(context->general.regs.x1);
    const int flags = static_cast<int>(context->general.regs.x2);
    const size_t module = match_module(dirfd, path, flags);
    if (module == SIZE_MAX) {
        return;
    }

    const char *image = refresh_image_file(module);
    if (image == nullptr) {
        return;
    }

    context->general.regs.x1 = reinterpret_cast<uint64_t>(image);
    log_redirect("raw openat", path, image);
}

// libc 层：open/openat/open2/openat2/fopen/freopen/creat 的最终路径。
const char *on_open_path(const char *path, int flags) {
    const size_t module = match_module(AT_FDCWD, path, flags);
    if (module == SIZE_MAX) {
        return nullptr;
    }
    const char *image = refresh_image_file(module);
    if (image != nullptr) {
        log_redirect("open", path, image);
    }
    return image;
}

}  // namespace

size_t find_redirect_module(int dirfd, const char *path, int flags) {
    return match_module(dirfd, path, flags);
}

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
        // 这里是 preload 早期，TMPDIR 往往还没被 ActivityThread 设上；不要因此
        // 放弃安装。容器会在第一次真正命中时再建（refresh_image_file 里重试）。
        LOGI("crc: image container not ready yet (early preload), will create it on first hit");
    }

    // 1. raw svc 层。观察者要在应用 so 被 dlopen 之前注册，等加载监听扫描到它们
    //    时才会把 openat 站点 instrument 起来。
    const bool svc_ready =
        box::syscall_hook::register_svc_observer(static_cast<int>(__NR_openat), &on_svc_openat);

    // 1b. 匿名 svc 跳板 + 直连 openat2：检测方可以自己 mmap 一页匿名内存执行
    //     svc，从而绕过上面这个“so 文本段”观察者。svc bridge 会在它把跳板页
    //     mprotect 成 r-x 时把跳板改接到 gate（见 crc_svcbridge.cpp）。
    install_svc_bridge();

    // 2. libc 层。
    box::io::set_open_path_filter(&on_open_path);

    // 2b. fd 身份修正。open 被换成镜像之后，返回值是一个指向镜像的 fd：只要一次
    //     fstat 或 readlink("/proc/self/fd/N") 就能看穿（大小差 slack、inode
    //     不同、链接指向 .art_cache_*.bin）。这里接管 io 的三个过滤挂点，把这类
    //     fd 的 stat 与 readlink 结果还原成真实模块。
    install_view_filters();

    g_installed.store(true, std::memory_order_release);
    LOGI("crc: file redirect installed (%zu module image file(s), raw svc=%s, fd view=%s)",
         ready_image_file_count(), svc_ready ? "on" : "off",
         view_filters_installed() ? "on" : "off");
    // 把被索引的模块路径打出来：观察者/hook 只认这些路径（或同 dev+ino 的别名），
    // 日志里对不上时就能立刻看出是“路径不一致”还是“根本没触发”。
    for (size_t i = 0; i < image_module_count(); ++i) {
        // 用拷贝而不是 image_module_at()：活动表可能在日志这几次调用之间被整体
        // 替换（巡检线程插桩新 so 时就会），指向内部地址的指针到时已经过期。
        char module_path[PATH_MAX];
        if (copy_image_module_path(i, module_path, sizeof(module_path))) {
            LOGI("crc: target module [%zu] %s", i, module_path);
        }
    }

    // 自检：走 libc 的 open 打开目标模块，确认 open 过滤器真的把路径换成了镜像，
    // 并且 fd 身份修正把 readlink / fstat 又还原成了真实模块。
    // 这里只能验证 libc 层；raw svc 层要看下面的 "crc: <source>(path) -> image" 日志。
    {
        // 拷一份再用：运行期追加模块会整体替换活动表，而下面这几步要连续把路径
        // 交给 open/日志，中间一旦插进一次发布，指针就指向旧内容了。
        char module_path[PATH_MAX];
        if (copy_image_module_path(0, module_path, sizeof(module_path))) {
            const int fd = open(module_path, O_RDONLY | O_CLOEXEC);
            if (fd >= 0) {
                // readlink 走裸 syscall：libc 的 readlink 已经被视图过滤器改回真实
                // 路径了，这里要看的恰恰是内核里那个镜像路径。
                char link_path[64];
                char raw_target[PATH_MAX];
                snprintf(link_path, sizeof(link_path), "/proc/self/fd/%d", fd);
                const long raw = ::syscall(__NR_readlinkat, AT_FDCWD, link_path, raw_target,
                                           static_cast<long>(sizeof(raw_target) - 1));
                if (raw > 0) {
                    raw_target[raw] = '\0';
                } else {
                    raw_target[0] = '\0';
                }

                char view_target[PATH_MAX];
                const ssize_t n = readlink(link_path, view_target, sizeof(view_target) - 1);
                if (n > 0) {
                    view_target[n] = '\0';
                } else {
                    view_target[0] = '\0';
                }

                struct stat st {};
                const int stat_ok = fstat(fd, &st) == 0;
                LOGI("crc: self-test open(%s) -> fd=%d kernel=%s view=%s fstat_size=%lld",
                     module_path, fd, raw_target, view_target,
                     stat_ok ? static_cast<long long>(st.st_size) : -1LL);
                close(fd);
            } else {
                LOGW("crc: self-test open(%s) failed: %s", module_path, strerror(errno));
            }
        }
    }
}

bool file_hooks_installed() {
    return g_installed.load(std::memory_order_acquire);
}

}  // namespace box::crc
