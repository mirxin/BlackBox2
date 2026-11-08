#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "crc_init.h"

#include <cstdlib>
#include <cstring>

#include "crc_image.h"
#include "crc_filehook.h"
#include "crc_memread.h"
#include "crc_snapshot.h"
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

    // 2. 先把镜像容器建起来（只建容器、不填内容），再决定内存侧要不要伪装。
    //
    //    顺序很关键：crc_memread 的那一整套 libc inline hook **只在还有模块没有
    //    容器时**才需要（见 install_memory_hooks 的说明）。容器一就绪，磁盘侧就能
    //    讲“文件内容 = 活内存”这个故事，内存侧必须保持活内存原样，再挂 read /
    //    pread 的补丁对结果毫无影响，却会在 libc 的**可执行段**里留下入口改写 ——
    //    那正是检测方按 maps 区间逐段 CRC 时能抓到的东西。所以容器必须先就绪，
    //    判据才有意义。
    const size_t containers = prepare_image_files();
    LOGI("crc: %zu image container(s) ready", containers);

    // 3. 内存读取 hook：read(/proc/<pid>/mem)、pread*、process_vm_readv、ptrace。
    //    只对“镜像容器没建起来的模块”生效，全部就绪时会整个跳过，不碰 libc 代码页。
    install_memory_hooks();

    // 4. “磁盘侧”重定向：把对目标模块文件的只读打开导向活内存镜像。
    //    放在最后装完即可：镜像内容在第一次命中时按当时内存生成，天然包含前面
    //    所有模块装上的补丁；之后的变化由每次命中时的重建覆盖。
    install_file_hooks();

    g_once.finish();
    LOGI("crc: init done (memory hooks=%s, file redirect=%s)",
         memory_hooks_installed() ? "on" : "off",
         file_hooks_installed() ? "on" : "off");
}

}  // namespace box::crc
