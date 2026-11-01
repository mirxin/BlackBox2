#ifndef BOX_IO_EXEC_ENV_H
#define BOX_IO_EXEC_ENV_H

#include "exec_shim.h"

namespace box::io {

// 组装 execve 的 envp：把调用方环境里指向访客路径的条目映射到真实路径，
// 并按需注入 BOX_IO_* 与 LD_PRELOAD/LD_LIBRARY_PATH。
struct ExecEnvRequest {
    char *const *envp;             // 调用方 envp，可为 nullptr
    const char *guest_elf;         // 要加载的访客 ELF，可为 nullptr
    const char *syscall_hook_env;  // 已拼好的 "BOX_VM_...=..."，可为空串
    bool inject_guest;             // 是否注入 shim 与 BOX_IO_* 配置
    const ShimPaths *shim;         // 已定位的 shim，可为 nullptr
};

// 返回最终 envp；返回 nullptr 表示溢出或不可用，调用方应沿用原 envp。
char *const *build_exec_env(const ExecEnvRequest &request);

}  // namespace box::io

#endif  // BOX_IO_EXEC_ENV_H
