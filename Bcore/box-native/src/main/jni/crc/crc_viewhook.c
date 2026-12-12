#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "crc/crc.h"

#include <fcntl.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "io/io.h"
#include "log.h"

// 老内核/老 NDK 头文件里可能没有这些定义。
#ifndef AT_EMPTY_PATH
#define AT_EMPTY_PATH 0x1000
#endif
#ifndef STATX_BASIC_STATS
#define STATX_BASIC_STATS 0x000007ffU
#endif
#ifndef SYS_statx
#ifdef __NR_statx
#define SYS_statx __NR_statx
#endif
#endif

// C: 旧实现是 `namespace box { namespace { ... } }`，C 里改成文件级 static +
//    `box_crc_` 前缀的导出函数。

static _Atomic bool g_installed;

// 「这个 fd 是不是镜像」的确认步骤。readlinkat 要写 path 缓冲，放在线程局部：fstat
// 是最高频调用之一，不能为它上栈几百字节，也不能加锁。
//
// C: `thread_local` → `_Thread_local`（两者语义相同）。
static bool confirm_image_fd(int fd, size_t *module_out) {
    if (fd < 0 || module_out == NULL) {
        return false;
    }
    static _Thread_local char link[64];
    static _Thread_local char target[PATH_MAX];
    int length = snprintf(link, sizeof(link), "/proc/self/fd/%d", fd);
    if (length <= 0 || (size_t)length >= sizeof(link)) {
        return false;
    }
    // 裸 syscall：io 模块的 readlink hook 会做反向映射，这里要的是内核原文。
    long count =
            syscall(__NR_readlinkat, AT_FDCWD, link, target, (long)(sizeof(target) - 1));
    if (count <= 0) {
        return false;
    }
    target[count] = '\0';
    size_t module = box_crc_module_index_for_image_path(target);
    if (module == SIZE_MAX) {
        return false;
    }
    *module_out = module;
    return true;
}

// 先按大小做 O(模块数) 的整数比较。镜像容器大小 = 模块真实大小 + kImageSlackBytes，
// 这是绝对路径镜像与 memfd 镜像共有的特征，且不需要任何系统调用。
static bool size_matches_container(uint64_t size) {
    return box_crc_image_module_size_matches(size, BOX_CRC_IMAGE_SLACK_BYTES);
}

// 把真实模块文件的 stat 填进 *info。用裸 syscall 而不是 stat()：stat 自己也在这条
// hook 链上，递归进去只会更慢、更容易出意外。
//
// 路径先拷进线程局部缓冲再用：image_module_at() 给的是活动表内部地址，运行期追加模块
// 会整体替换表，把那个指针直接交给内核就是在赌发布不会插进来。
static bool read_module_stat(size_t module_index, struct stat *info) {
    if (info == NULL) {
        return false;
    }
    static _Thread_local char path[PATH_MAX];
    if (!box_crc_copy_image_module_path(module_index, path, sizeof(path))) {
        return false;
    }
    struct stat real;
    memset(&real, 0, sizeof(real));
    if (syscall(__NR_newfstatat, AT_FDCWD, path, &real, 0) != 0) {
        return false;
    }
    // C: `*info = real;` —— 结构体赋值，C 里等价。
    memcpy(info, &real, sizeof(*info));
    return true;
}

static bool read_module_statx(size_t module_index, struct statx *info) {
    if (info == NULL) {
        return false;
    }
#ifdef SYS_statx
    static _Thread_local char path[PATH_MAX];
    if (!box_crc_copy_image_module_path(module_index, path, sizeof(path))) {
        return false;
    }
    struct statx real;
    memset(&real, 0, sizeof(real));
    if (syscall(SYS_statx, AT_FDCWD, path, 0, STATX_BASIC_STATS, &real) != 0) {
        return false;
    }
    memcpy(info, &real, sizeof(*info));
    return true;
#else
    (void)module_index;
    (void)info;
    return false;
#endif
}

static bool on_fd_stat(int fd, struct stat *info) {
    if (info == NULL) {
        return false;
    }
    // 一级：大小必须正好等于某个镜像容器。绝大多数 fd 在这里就被否掉，一次系统调用
    // 都不发。
    if (!size_matches_container((uint64_t)info->st_size)) {
        return false;
    }
    // 二级：大小对上了，再确认这个 fd 内核侧确实指向镜像。
    size_t module = SIZE_MAX;
    if (!confirm_image_fd(fd, &module)) {
        return false;
    }
    return read_module_stat(module, info);
}

static bool on_fd_statx(int fd, struct statx *info) {
    if (info == NULL) {
        return false;
    }
    if ((info->stx_mask & STATX_SIZE) != 0 &&
        !size_matches_container((uint64_t)info->stx_size)) {
        return false;
    }
    size_t module = SIZE_MAX;
    if (!confirm_image_fd(fd, &module)) {
        return false;
    }
    return read_module_statx(module, info);
}

// 路径视图：镜像路径 -> 真实模块路径。
//
// 两个入口共用：readlink 的结果（镜像 fd 的链接目标），以及 stat/access 的输入路径
// （检测方枚举目录拿到文件名后自己拼路径来查）。两者都要还原成模块路径，否则“这个
// 路径指向的文件大小/inode 与 libc 不符”立刻成立。
//
// 返回值放在线程局部缓冲里：调用方拿到后是立刻下发内核（readlink 拷进调用方缓冲、stat
// 直接进内核拷贝），中间不会再有第二次过滤器调用，所以单个缓冲够用；用缓冲而不是活动
// 表里的指针，是因为运行期追加模块会整体替换表。
static const char *on_path_view(const char *path) {
    if (path == NULL) {
        return NULL;
    }
    // ".art_cache_" 里包含 '/' 的可能性为零，一次子串否定就够了。
    if (path[0] == '\0' || strstr(path, ".art_cache_") == NULL) {
        return NULL;
    }
    size_t module = box_crc_module_index_for_image_path(path);
    if (module == SIZE_MAX) {
        return NULL;
    }
    static _Thread_local char view[PATH_MAX];
    if (!box_crc_copy_image_module_path(module, view, sizeof(view))) {
        return NULL;
    }
    return view;
}

// 目录项遮蔽：把镜像容器目录与镜像文件本身从枚举结果里去掉。
//
// 前面的过滤器管的是“某个路径/某个 fd 看起来是什么”，但检测方还有一条完全不需要知道
// 路径的手段：把应用目录（/data/data/<pkg>/cache、/data/user/0/...）整个递归枚举一遍，
// 找“不属于这个应用的文件”。镜像文件必然落在某个可写目录里，而
// .art_cache_<pid>_<idx>.bin 这个命名与 .artwork 这个目录名都是极强的特征，一眼就能认
// 出来。存在性没法用内容伪装，只能在 getdents64 这一层拿掉。
//
// 两个名字都只由 crc 自己产生，不会误伤应用的真实文件。
static bool on_dirent_hide(const char *name) {
    if (name == NULL) {
        return false;
    }
    // 逐字符比较而不是 strcmp：绝大多数目录项在第一字节就不匹配。
    static const char g_container_dir[] = ".artwork";
    static const char g_image_prefix[] = ".art_cache_";
    const char *dir = g_container_dir;
    const char *item = name;
    while (*dir != '\0' && *dir == *item) {
        ++dir;
        ++item;
    }
    if (*dir == '\0' && *item == '\0') {
        return true;
    }
    const char *prefix = g_image_prefix;
    item = name;
    while (*prefix != '\0' && *prefix == *item) {
        ++prefix;
        ++item;
    }
    return *prefix == '\0';
}

bool box_crc_stat_from_module(size_t module_index, struct stat *info) {
    return read_module_stat(module_index, info);
}

const char *box_crc_image_view_path(const char *path) {
    return on_path_view(path);
}

void box_crc_install_view_filters(void) {
    if (atomic_load_explicit(&g_installed, memory_order_acquire)) {
        return;
    }
    if (box_crc_image_module_count() == 0) {
        LOGW("crc: no target module indexed, fd view filters stay disabled");
        return;
    }

    box_io_set_fd_stat_filter(&on_fd_stat);
    box_io_set_fd_statx_filter(&on_fd_statx);
    box_io_set_path_view_filter(&on_path_view);
    box_io_set_dirent_hide_filter(&on_dirent_hide);

    atomic_store_explicit(&g_installed, true, memory_order_release);
    LOGI("crc: fd view filters installed (fstat, statx, readlink, getdents64)");
}

bool box_crc_view_filters_installed(void) {
    return atomic_load_explicit(&g_installed, memory_order_acquire);
}
