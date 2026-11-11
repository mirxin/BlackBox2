#ifndef BOX_HIDE_HIDE_INIT_H
#define BOX_HIDE_HIDE_INIT_H

// 隐藏模块的 preload 入口。
//
// 由 preload 框架在早期调用，完成两件事：
//   1. 安装 /proc/self/maps 的 read 过滤（map hider），隐藏 inline hook 痕迹；
//   2. 把本库同目录下的注入库的内存映射替换为匿名映射（memory hider），使其不再
//      出现在 maps 中。
//
// 要处理的库不再写死在这里：遍历 config/framework_config 的 hidden 表（运行时由宿主
// link service 下发，编译期兜底表见 config/framework_config.h）。
//
// 原逻辑位于 Java 侧 ClientMain，现迁移到 native，宿主与访客共用。
namespace box::hide {

// preload 阶段入口。幂等，可在宿主与访客进程中调用。
void preload_init();

}  // namespace box::hide

#endif  // BOX_HIDE_HIDE_INIT_H
