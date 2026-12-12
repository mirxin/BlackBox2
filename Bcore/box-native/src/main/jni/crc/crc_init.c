#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "crc/crc.h"

#include "hook/hook.h"
#include "log.h"

// C: 旧实现是 `namespace box { namespace { Hook::Once g_once; } }`。C 里用
//    box_hook_once_t + BOX_HOOK_ONCE_INIT 显式初始化（旧的 Hook::Once 是带默认构造的
//    全局对象，零状态即 kIdle）。
static box_hook_once_t g_once = BOX_HOOK_ONCE_INIT;

void box_crc_preload_init(void) {
    if (!box_hook_once_begin(&g_once)) {
        LOGD("crc: init already started, skipped");
        return;
    }

    // 必须在装 hook 之前完成：索引过程本身要用 open/mmap。
    size_t ranges = box_crc_prepare_images();
    if (ranges == 0) {
        LOGW("crc: no PT_LOAD ranges indexed, memory sanitizing stays disabled");
        box_hook_once_finish(&g_once);
        return;
    }
    LOGI("crc: %zu PT_LOAD range(s) ready", ranges);

    // 顺序很关键：memory hooks 只在还有模块没有容器时才需要（见
    // install_memory_hooks）。容器一就绪，磁盘侧就能讲“文件内容 = 活内存”这个
    // 故事，内存侧必须保持活内存原样；再挂 read/pread 补丁对结果毫无影响，却会在
    // libc 的可执行段里留下入口改写——那正是检测方按 maps 区间逐段 CRC 能抓到的
    // 东西。所以容器必须先就绪，判据才有意义。
    size_t containers = box_crc_prepare_image_files();
    LOGI("crc: %zu image container(s) ready", containers);

    box_crc_install_memory_hooks();

    // 放在最后：镜像内容在第一次命中时按当时内存生成，天然包含前面所有模块装上的
    // 补丁；之后的变化由每次命中时的重建覆盖。
    box_crc_install_file_hooks();

    box_hook_once_finish(&g_once);
    LOGI("crc: init done (memory hooks=%s, file redirect=%s)",
         box_crc_memory_hooks_installed() ? "on" : "off",
         box_crc_file_hooks_installed() ? "on" : "off");
}
