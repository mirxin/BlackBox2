#ifndef BOX_IO_EXEC_UTIL_H
#define BOX_IO_EXEC_UTIL_H

#include <stddef.h>

// exec 相关的文件格式探测。
//
// shebang、ELF 魔数、DT_RUNPATH 都在进入 libc hook 之前被内核或链接器消费，
// 只能在 execve hook 里主动读出来：解释器路径决定 argv 展开，ELF 决定是否用
// 系统链接器代跑，DT_RUNPATH 要转成 LD_LIBRARY_PATH。
//
// 这些函数可能跑在 vfork 子进程里，所以只用栈缓冲和 sys_* 入口。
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

// 只读文件首部完成分类；interpreter/argument 超长时截断。
void inspect_exec_file(const char *path, ExecFileInfo &info);

// 便捷判断：文件是否是 ELF（不分配内存）。
bool is_elf_file_fast(const char *path);

// 读取 DT_RUNPATH（优先）或 DT_RPATH 的原始字符串（':' 分隔，未拆分）。
// 返回写入 out 的长度（不含 '\0'），没有时返回 0。
size_t read_elf_runpath_into(const char *path, char *out, size_t capacity);

}  // namespace box::io

#endif  // BOX_IO_EXEC_UTIL_H
