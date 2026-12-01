#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "crc/crc.h"

#include "hook/hook.h"
#include "log.h"

namespace box {
namespace {

Hook::Once g_once;

}  // namespace

void Crc::preload_init() {
    if (!g_once.begin()) {
        LOGD("crc: init already started, skipped");
        return;
    }

    // 必须在装 hook 之前完成：索引过程本身要用 open/mmap。
    size_t ranges = Crc::prepare_images();
    if (ranges == 0) {
        LOGW("crc: no PT_LOAD ranges indexed, memory sanitizing stays disabled");
        g_once.finish();
        return;
    }
    LOGI("crc: %zu PT_LOAD range(s) ready", ranges);

    // 顺序很关键：memory hooks 只在还有模块没有容器时才需要（见
    // install_memory_hooks）。容器一就绪，磁盘侧就能讲“文件内容 = 活内存”这个
    // 故事，内存侧必须保持活内存原样；再挂 read/pread 补丁对结果毫无影响，却会在
    // libc 的可执行段里留下入口改写——那正是检测方按 maps 区间逐段 CRC 能抓到的
    // 东西。所以容器必须先就绪，判据才有意义。
    size_t containers = Crc::prepare_image_files();
    LOGI("crc: %zu image container(s) ready", containers);

    Crc::install_memory_hooks();

    // 放在最后：镜像内容在第一次命中时按当时内存生成，天然包含前面所有模块装上的
    // 补丁；之后的变化由每次命中时的重建覆盖。
    Crc::install_file_hooks();

    g_once.finish();
    LOGI("crc: init done (memory hooks=%s, file redirect=%s)",
         Crc::memory_hooks_installed() ? "on" : "off",
         Crc::file_hooks_installed() ? "on" : "off");
}

}  // namespace box
