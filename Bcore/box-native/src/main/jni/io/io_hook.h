#ifndef BOX_IO_IO_HOOK_H
#define BOX_IO_IO_HOOK_H

// IO 路径重定向模块的公共入口。
//
// 该模块 hook 掉 libc 中所有接收路径参数的 IO 函数，在真正下发到内核之前
// 调用 io/redirect 做虚拟化路径映射。
//
// 线程安全：
//   - init_file_redirect_hooks() 可被任意线程并发调用，内部只安装一次；
//   - 安装过程中，已上线的 hook 会自动回退到 syscall，不会读到空指针；
//   - 重定向规则所需的配置（userId / 前缀）由 io/redirect 加锁保护。
namespace box::io {

// 初始化文件操作重定向 Hook。幂等，并发安全。
void init_file_redirect_hooks();

// preload 阶段入口：先从环境变量读取访客重定向配置，再安装 Hook。
// 环境变量：BOX_IO_INTERNAL_PREFIX / BOX_IO_EXTERNAL_PREFIX / BOX_IO_USER_ID /
//           BOX_IO_HOST_PACKAGE。
// 无环境配置时等价于 init_file_redirect_hooks()。幂等，并发安全。
void preload_init();

}  // namespace box::io

#endif  // BOX_IO_IO_HOOK_H
