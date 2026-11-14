#ifndef BOX_IO_IO_HOOK_H
#define BOX_IO_IO_HOOK_H

// hook 掉 libc 中所有接收路径参数的 IO 函数，在下发内核前做虚拟化映射。
namespace box::io {

// 幂等，并发安全。
void init_file_redirect_hooks();

// preload 入口。重定向配置由 link 模块先行写入快照，这里不读环境变量。
void preload_init();

}  // namespace box::io

#endif  // BOX_IO_IO_HOOK_H
