#ifndef BOX_IO_EXEC_ENV_H
#define BOX_IO_EXEC_ENV_H

#include "exec_shim.h"

namespace box::io {

// 组装 execve 的 envp：调用方条目里的访客路径映射成真实路径，并按需注入 LD_PRELOAD、LD_LIBRARY_PATH 与 BOX_VPID。
struct ExecEnvRequest {
    char *const *envp;   // 调用方 envp，可为 nullptr
    const char *guest_elf;  // 要加载的访客 ELF，可为 nullptr
    bool inject_guest;   // 是否注入 shim 与 BOX_VPID
    const ShimPaths *shim;  // 已定位的 shim，可为 nullptr
};

// nullptr 表示溢出或不可用，调用方沿用原 envp。
char *const *build_exec_env(const ExecEnvRequest &request);

}  // namespace box::io

#endif  // BOX_IO_EXEC_ENV_H
