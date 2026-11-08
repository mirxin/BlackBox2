#ifndef BOX_IO_IO_HOOK_H
#define BOX_IO_IO_HOOK_H

// IO 路径重定向模块入口：hook 掉 libc 中所有接收路径参数的 IO 函数，在下发内核之前
// 做虚拟化路径映射。安装可被任意线程并发调用且只生效一次；安装窗口内已上线的 hook
// 自动回退到裸 syscall，不会读到空 trampoline。
namespace box::io {

// 初始化文件操作重定向 Hook。幂等，并发安全。
void init_file_redirect_hooks();

// preload 入口：安装 hook。重定向配置（目录前缀 / user id / 宿主包名 / vpid）由 link
// 模块先行从宿主 service 取回并发布到快照里，这里不再读任何 BOX_IO_* 环境变量。幂等。
void preload_init();

}  // namespace box::io

#endif  // BOX_IO_IO_HOOK_H
