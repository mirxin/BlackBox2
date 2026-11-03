#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "crc_init.h"

#include <cstdlib>
#include <cstring>

#include "crc_image.h"
#include "crc_filehook.h"
#include "crc_memread.h"
#include "hook/hook_once.h"
#include "log.h"

namespace box::crc {
namespace {

box::hook::InstallOnce g_once;

bool disabled_by_env() {
    const char *value = getenv("BOX_CRC_DISABLE");
    return value != nullptr && strcmp(value, "1") == 0;
}

}  // namespace

void preload_init() {
    if (!g_once.begin()) {
        LOGD("crc: init already started, skipped");
        return;
    }

    if (disabled_by_env()) {
        LOGI("crc: disabled by BOX_CRC_DISABLE=1");
        g_once.finish();
        return;
    }

    // 1. 把目标模块的磁盘镜像建立成“PT_LOAD -> 文件偏移”的索引。
    //    必须在装 hook 之前完成：索引过程本身要用 open/mmap，装完 hook 后
    //    这些调用还会经过我们自己（虽然用的是裸系统调用，顺序清楚一点更稳妥）。
    const size_t ranges = prepare_images();
    if (ranges == 0) {
        LOGW("crc: no PT_LOAD ranges indexed, memory sanitizing stays disabled");
        g_once.finish();
        return;
    }
    LOGI("crc: %zu PT_LOAD range(s) ready", ranges);

    // 2. 安装内存读取 hook：read(/proc/<pid>/mem)、pread*、process_vm_readv、ptrace。
    //
    //    注意这一层现在只对“镜像容器没建起来的模块”生效（见 sanitize_memory 的
    //    说明）：两个方向的伪装必须讲同一个故事，而检测方可以直接解引用自己的
    //    地址空间，内存侧的事实只能是活内存。容器就绪的模块一律以磁盘侧镜像为准，
    //    内存侧不再改写。
    install_memory_hooks();

    // 3. 安装“磁盘侧”重定向：把对目标模块文件的只读打开导向活内存镜像。
    //    必须在 install_memory_hooks 之后：镜像内容取自当前内存，晚一点建才能
    //    把前面装的 hook 补丁一起包含进去（之后的变化由每次命中时重建覆盖）。
    install_file_hooks();

    g_once.finish();
    LOGI("crc: init done (memory hooks=%s, file redirect=%s)",
         memory_hooks_installed() ? "on" : "off",
         file_hooks_installed() ? "on" : "off");
}

}  // namespace box::crc
