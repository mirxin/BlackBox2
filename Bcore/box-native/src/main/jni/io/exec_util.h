#ifndef BOX_IO_EXEC_UTIL_H
#define BOX_IO_EXEC_UTIL_H

#include <stddef.h>

// exec 相关的“文件格式探测”工具。
//
// 这些信息被内核或动态链接器在进入 libc hook 之前就直接消费，因此必须在
// execve hook 里主动读出来再决定如何转发：
//   - shebang：内核据此 exec 解释器，解释器路径不会被任何 libc hook 看到；
//   - ELF 魔数：只有真正的 ELF 才能交给系统链接器代跑；
//   - DT_RUNPATH/DT_RPATH：链接器直接走 syscall 打开依赖库，同样绕过 hook。
//
// execve hook 运行在 bionic 的 vfork 子进程里，不能碰堆、不能取锁、不能打日志
// （见 io/redirect.h 的说明），所以这里只提供栈缓冲区版本。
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
