#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "crc/crc.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "io/io.h"
#include "log.h"
#include "syscall/syscall.h"

// C: 旧实现是 `namespace box { namespace { ... } }`，C 里改成文件级 static +
//    `box_crc_` 前缀的导出函数。

static _Atomic bool g_installed;

// 前几次命中用 LOGI 打出来：验证“观察者确实被触发、镜像路径确实可用”。之后退回
// LOGD，避免刷日志。
static _Atomic int g_hit_logs;
#define BOX_CRC_HIT_LOG_LIMIT 8

static void log_redirect(const char *source, const char *path, const char *image) {
    if (atomic_fetch_add_explicit(&g_hit_logs, 1, memory_order_relaxed) < BOX_CRC_HIT_LOG_LIMIT) {
        LOGI("crc: %s(%s) -> %s", source, path, image);
    } else {
        LOGD("crc: %s(%s) -> %s", source, path, image);
    }
}

// 只读、不改文件内容的打开才值得重定向：
//   - O_WRONLY/O_RDWR（应用自己写文件）必须走真实路径；
//   - O_CREAT/O_TRUNC/O_EXCL 会改文件，绝对不能指向镜像。
static bool is_plain_read(int flags) {
    if ((flags & O_ACCMODE) != O_RDONLY) {
        return false;
    }
    return (flags & (O_CREAT | O_TRUNC | O_EXCL)) == 0;
}

// 检测方除了直接打开 maps 里的路径，还可能打开 /proc/<pid>/map_files/<a>-<b> 来读“这条
// 映射背后的文件”；那里同样得换成镜像，否则内容比对会露。
static bool is_proc_map_files_path(const char *path) {
    const char *tail = strstr(path, "/map_files/");
    return tail != NULL && tail[11] != '\0';
}

// openat(dirfd, "libc.so", O_RDONLY) 这种相对路径：先按 dirfd 反查目录，再拼成绝对
// 路径后走同一套判定。
//
// 检测方目前传的是绝对路径，但 dirfd 形式是 openat 的原生用法，随手就能写出来；这里用
// raw syscall 读链接，避免再被自己的 readlink hook 绕一圈。
static const char *resolve_relative_path(int dirfd, const char *path, char *buffer,
                                         size_t size) {
    if (dirfd == AT_FDCWD || buffer == NULL || size < 2) {
        return NULL;
    }

    char link[64];
    int length = snprintf(link, sizeof(link), "/proc/self/fd/%d", dirfd);
    if (length <= 0 || (size_t)length >= sizeof(link)) {
        return NULL;
    }

    long count = syscall(__NR_readlinkat, AT_FDCWD, link, buffer, (long)(size - 1));
    if (count <= 0) {
        return NULL;
    }
    buffer[count] = '\0';

    // 已删除的目录会带上 " (deleted)" 后缀。
    const char *deleted = strstr(buffer, " (deleted)");
    if (deleted != NULL) {
        buffer[deleted - buffer] = '\0';
    }

    size_t base = strlen(buffer);
    if (base == 0 || buffer[0] != '/') {
        return NULL;
    }

    // 目录可能已经以 '/' 结尾。
    if (buffer[base - 1] == '/') {
        if (base + strlen(path) + 1 > size) {
            return NULL;
        }
        snprintf(buffer + base, size - base, "%s", path);
    } else {
        if (base + 1 + strlen(path) + 1 > size) {
            return NULL;
        }
        snprintf(buffer + base, size - base, "/%s", path);
    }
    return buffer;
}

// 返回命中的模块下标；SIZE_MAX 表示不是目标模块。
static size_t match_module(int dirfd, const char *path, int flags) {
    if (path == NULL || path[0] == '\0' || !is_plain_read(flags)) {
        return SIZE_MAX;
    }

    char resolved[PATH_MAX];
    if (path[0] != '/') {
        const char *absolute = resolve_relative_path(dirfd, path, resolved, sizeof(resolved));
        if (absolute == NULL) {
            return SIZE_MAX;
        }
        path = absolute;
    }

    bool under_proc = strncmp(path, "/proc/", 6) == 0;
    bool via_map_files = under_proc && is_proc_map_files_path(path);
    // 其余 /proc 下的读取（maps、fd 等）必须保持真实内容，否则检测方的 map_files
    // 一致性检查会直接发现异常。
    if (under_proc && !via_map_files) {
        return SIZE_MAX;
    }

    if (!via_map_files) {
        // 先按 basename 预筛：进程里绝大多数 open 与目标模块无关，这样每次只需要几次
        // 短 strcmp，不必对每个模块路径做一遍 strlen + 前缀比较。image_module_name_matches
        // 内部先比首字符，绝大多数路径在第一个字符上就被排除，整轮扫描在一次读者护栏内
        // 完成，不会读到发布中途的混合视图。
        const char *slash = strrchr(path, '/');
        const char *base = slash != NULL ? slash + 1 : path;
        if (!box_crc_image_module_name_matches(base)) {
            return SIZE_MAX;
        }

        size_t direct = box_crc_find_image_module(path);
        if (direct != SIZE_MAX) {
            return direct;
        }
    }

    // 同一文件可能以不同路径出现（/system/lib64/libc.so 与 /apex/... 互为符号链接或
    // bind mount），用 dev/ino 认身份。map_files 的 basename 是 "<start>-<end>"，也只能
    // 靠身份识别。
    struct stat st;
    memset(&st, 0, sizeof(st));
    if (syscall(__NR_newfstatat, AT_FDCWD, path, &st, 0) != 0) {
        return SIZE_MAX;
    }
    return box_crc_find_image_module_by_identity((uint64_t)st.st_dev, (uint64_t)st.st_ino);
}

// raw svc 层：应用 so 里的 `svc #0` 在 openat 之前被 Dobby 拦下，这里把 x1（path 指针）
// 换成镜像文件路径。svc 紧随回调执行，路径字符串由 snapshot 保证长期有效且不再改写。
static void on_svc_openat(void *site, DobbyRegisterContext *context) {
    (void)site;
    if (context == NULL) {
        return;
    }
    if ((int)context->general.regs.x8 != (int)__NR_openat) {
        return;
    }

    int dirfd = (int)context->general.regs.x0;
    const char *path = (const char *)context->general.regs.x1;
    int flags = (int)context->general.regs.x2;
    size_t module = match_module(dirfd, path, flags);
    if (module == SIZE_MAX) {
        return;
    }

    const char *image = box_crc_refresh_image_file(module);
    if (image == NULL) {
        return;
    }

    context->general.regs.x1 = (uint64_t)image;
    log_redirect("raw openat", path, image);
}

// libc 层：open/openat/open2/openat2/fopen/freopen/creat 的最终路径。
static const char *on_open_path(const char *path, int flags) {
    size_t module = match_module(AT_FDCWD, path, flags);
    if (module == SIZE_MAX) {
        return NULL;
    }
    const char *image = box_crc_refresh_image_file(module);
    if (image != NULL) {
        log_redirect("open", path, image);
    }
    return image;
}

size_t box_crc_find_redirect_module(int dirfd, const char *path, int flags) {
    return match_module(dirfd, path, flags);
}

void box_crc_install_file_hooks(void) {
    if (atomic_load_explicit(&g_installed, memory_order_acquire)) {
        return;
    }
    if (box_crc_image_module_count() == 0) {
        LOGW("crc: no target module indexed, file redirect stays disabled");
        return;
    }

    // 先把镜像容器建好（此时不填内容）：真正的内容在第一次命中时按当时的内存重建，
    // 避免为没人读的模块白复制一份。
    box_crc_prepare_image_files();
    if (box_crc_ready_image_file_count() == 0) {
        // 这里是 preload 早期，TMPDIR 往往还没被 ActivityThread 设上；不要因此放弃
        // 安装。容器会在第一次真正命中时再建。
        LOGI("crc: image container not ready yet (early preload), will create it on first hit");
    }

    // 1. raw svc 层。观察者要在应用 so 被 dlopen 之前注册，等加载监听扫描到它们时才会
    //    把 openat 站点 instrument 起来。
    bool svc_ready = box_syscall_register_svc_observer((int)__NR_openat, &on_svc_openat);

    // 1b. 匿名 svc 跳板 + 直连 openat2：检测方可以自己 mmap 一页匿名内存执行 svc，从而
    //     绕过上面这个“so 文本段”观察者。
    box_crc_install_svc_bridge();

    // 2. libc 层。
    box_io_set_open_path_filter(&on_open_path);

    // 2b. fd 身份修正。open 被换成镜像之后，返回值是一个指向镜像的 fd：只要一次 fstat
    //     或 readlink("/proc/self/fd/N") 就能看穿。这里接管 io 的三个过滤挂点，把这类
    //     fd 的 stat 与 readlink 结果还原成真实模块。
    box_crc_install_view_filters();

    atomic_store_explicit(&g_installed, true, memory_order_release);
    LOGI("crc: file redirect installed (%zu module image file(s), raw svc=%s, fd view=%s)",
         box_crc_ready_image_file_count(), svc_ready ? "on" : "off",
         box_crc_view_filters_installed() ? "on" : "off");
    // 把被索引的模块路径打出来：观察者/hook 只认这些路径（或同 dev+ino 的别名），日志
    // 里对不上时就能立刻看出是“路径不一致”还是“根本没触发”。
    for (size_t i = 0; i < box_crc_image_module_count(); ++i) {
        // 用拷贝而不是 image_module_at()：活动表可能在日志这几次调用之间被整体替换。
        char module_path[PATH_MAX];
        if (box_crc_copy_image_module_path(i, module_path, sizeof(module_path))) {
            LOGI("crc: target module [%zu] %s", i, module_path);
        }
    }

    // 自检：走 libc 的 open 打开目标模块，确认 open 过滤器真的把路径换成了镜像，并且
    // fd 身份修正把 readlink / fstat 又还原成了真实模块。这里只能验证 libc 层；raw svc
    // 层要看 "crc: <source>(path) -> image" 日志。
    char module_path[PATH_MAX];
    if (box_crc_copy_image_module_path(0, module_path, sizeof(module_path))) {
        int fd = open(module_path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            LOGW("crc: self-test open(%s) failed: %s", module_path, strerror(errno));
            return;
        }
        // readlink 走裸 syscall：libc 的 readlink 已经被视图过滤器改回真实路径了，这里
        // 要看的恰恰是内核里那个镜像路径。
        char link_path[64];
        char raw_target[PATH_MAX];
        snprintf(link_path, sizeof(link_path), "/proc/self/fd/%d", fd);
        long raw = syscall(__NR_readlinkat, AT_FDCWD, link_path, raw_target,
                           (long)(sizeof(raw_target) - 1));
        if (raw > 0) {
            raw_target[raw] = '\0';
        } else {
            raw_target[0] = '\0';
        }

        char view_target[PATH_MAX];
        ssize_t n = readlink(link_path, view_target, sizeof(view_target) - 1);
        if (n > 0) {
            view_target[n] = '\0';
        } else {
            view_target[0] = '\0';
        }

        struct stat st;
        memset(&st, 0, sizeof(st));
        bool stat_ok = fstat(fd, &st) == 0;
        LOGI("crc: self-test open(%s) -> fd=%d kernel=%s view=%s fstat_size=%lld",
             module_path, fd, raw_target, view_target,
             stat_ok ? (long long)st.st_size : -1LL);
        close(fd);
    }
}

bool box_crc_file_hooks_installed(void) {
    return atomic_load_explicit(&g_installed, memory_order_acquire);
}
