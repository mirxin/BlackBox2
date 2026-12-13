#ifndef BOX_EXEC_EXEC_H
#define BOX_EXEC_EXEC_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>

#include "hook/hook.h"

#ifdef __cplusplus
extern "C" {
#endif

// exec 模块：execve hook、LD_PRELOAD shim 定位、envp 组装、可执行文件格式探测。

typedef struct box_exec_shim_paths {
    char library[PATH_MAX];
    char directory[PATH_MAX];
} box_exec_shim_paths_t;

// 访客靠 shim(LD_PRELOAD) + shim 目录(LD_LIBRARY_PATH) + BOX_VPID 取回 clientconfig。
typedef struct box_exec_env_request {
    char *const *envp;         // 调用方 envp，可为 NULL
    const char *guest_elf;     // 要加载的访客 ELF，可为 NULL
    bool inject_guest;         // 是否注入 shim 与 BOX_VPID
    const box_exec_shim_paths_t *shim;  // 已定位的 shim，可为 NULL
} box_exec_env_request_t;

typedef enum box_exec_file_kind {
    BOX_EXEC_FILE_OTHER,   // 目录、普通数据文件、无 shebang 的脚本……
    BOX_EXEC_FILE_SCRIPT,  // 以 "#!" 开头的脚本
    BOX_EXEC_FILE_ELF,     // ELF64
} box_exec_file_kind_t;

typedef struct box_exec_file_info {
    box_exec_file_kind_t kind;
    char interpreter[256];
    char argument[256];
} box_exec_file_info_t;

// NULL 表示溢出或不可用，调用方沿用原 envp。
char *const *box_exec_build_exec_env(const box_exec_env_request_t *request);

void box_exec_resolve_guest_shim(const char *self_path, box_exec_shim_paths_t *out);

// path 是否在 shim 目录内。该目录是宿主真实路径，不能按虚拟根映射。
bool box_exec_is_shim_directory_path(const char *path, const box_exec_shim_paths_t *shim);

void box_exec_inspect_exec_file(const char *path, box_exec_file_info_t *info);

bool box_exec_is_elf_file_fast(const char *path);

// 读 DT_RUNPATH（优先）或 DT_RPATH 原串（':' 未拆分），返回写入长度，无则 0。
size_t box_exec_read_elf_runpath_into(const char *path, char *out, size_t capacity);

// execve 的原始实现槽：execve hook 由本模块独占安装，所以槽也放在这里，
// io 模块不再持有也不安装它。
extern box_hook_slot_t g_exec_execve;

int hooked_execve(const char *pathname, char *const argv[], char *const envp[]);

// 装 hook 前调一次：定位 shim、发布重定向快照（execve 在 vfork 子进程里不能分配/取锁）。
void box_exec_prepare_hook(void);

// preload 入口：先 prepare，再把 execve 装进 libc。
void box_exec_preload_init(void);

#ifdef __cplusplus
}
#endif

#endif  // BOX_EXEC_EXEC_H
