#ifndef BOX_IO_EXEC_UTIL_H
#define BOX_IO_EXEC_UTIL_H

#include <stddef.h>

// exec 文件格式探测：shebang 决定 argv 展开，ELF 决定是否用 linker64 代跑，DT_RUNPATH 转成 LD_LIBRARY_PATH。
namespace box::io {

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

void inspect_exec_file(const char *path, ExecFileInfo &info);

bool is_elf_file_fast(const char *path);

// 读 DT_RUNPATH（优先）或 DT_RPATH 原串（':' 未拆分），返回写入长度，无则 0。
size_t read_elf_runpath_into(const char *path, char *out, size_t capacity);

}  // namespace box::io

#endif  // BOX_IO_EXEC_UTIL_H
