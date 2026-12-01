#ifndef BOX_EXEC_EXEC_H
#define BOX_EXEC_EXEC_H

#include <limits.h>
#include <stddef.h>

namespace box {

// exec 模块：execve hook、LD_PRELOAD shim 定位、envp 组装、可执行文件格式探测。
class Exec {
public:
    struct ShimPaths {
        char library[PATH_MAX];
        char directory[PATH_MAX];
    };

    // 访客靠 shim(LD_PRELOAD) + shim 目录(LD_LIBRARY_PATH) + BOX_VPID 取回 clientconfig。
    struct ExecEnvRequest {
        char *const *envp;      // 调用方 envp，可为 nullptr
        const char *guest_elf;  // 要加载的访客 ELF，可为 nullptr
        bool inject_guest;      // 是否注入 shim 与 BOX_VPID
        const ShimPaths *shim;  // 已定位的 shim，可为 nullptr
    };

    enum class ExecFileKind {
        kOther,   // 目录、普通数据文件、无 shebang 的脚本……
        kScript,  // 以 "#!" 开头的脚本
        kElf,     // ELF64
    };

    struct ExecFileInfo {
        ExecFileKind kind = ExecFileKind::kOther;
        char interpreter[256] = {};
        char argument[256] = {};
    };

    // nullptr 表示溢出或不可用，调用方沿用原 envp。
    static char *const *build_exec_env(const ExecEnvRequest &request);

    static void resolve_guest_shim(const char *self_path, ShimPaths *out);

    // path 是否在 shim 目录内。该目录是宿主真实路径，不能按虚拟根映射。
    static bool is_shim_directory_path(const char *path, const ShimPaths &shim);

    static void inspect_exec_file(const char *path, ExecFileInfo &info);

    static bool is_elf_file_fast(const char *path);

    // 读 DT_RUNPATH（优先）或 DT_RPATH 原串（':' 未拆分），返回写入长度，无则 0。
    static size_t read_elf_runpath_into(const char *path, char *out, size_t capacity);
};

}  // namespace box

#endif  // BOX_EXEC_EXEC_H
