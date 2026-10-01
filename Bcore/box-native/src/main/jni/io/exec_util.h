#ifndef BOX_IO_EXEC_UTIL_H
#define BOX_IO_EXEC_UTIL_H

#include <string>
#include <vector>

// exec 相关的“文件格式探测”工具。
//
// 这些信息被内核或动态链接器在进入 libc hook 之前就直接消费，因此必须在
// execve hook 里主动读出来再决定如何转发：
//   - shebang：内核据此 exec 解释器，解释器路径不会被任何 libc hook 看到；
//   - ELF 魔数：只有真正的 ELF 才能交给系统链接器代跑；
//   - DT_RUNPATH/DT_RPATH：链接器直接走 syscall 打开依赖库，同样绕过 hook。
namespace box::io {

enum class ExecFileKind {
    kOther,   // 目录、普通数据文件、无 shebang 的脚本……
    kScript,  // 以 "#!" 开头的脚本
    kElf,     // ELF64
};

// 读取文件首部并分类。kScript 时额外回填解释器与可选参数。
ExecFileKind classify_exec_file(const char *path, std::string &interpreter,
                                std::string &argument);

// 便捷判断：文件是否是 ELF。
bool is_elf_file(const char *path);

// 读取 ELF64 的 DT_RUNPATH（优先）或 DT_RPATH，并按 ':' 拆分。
// 非 ELF、只读失败、或没有 RUNPATH/RPATH 时返回 false。
bool read_elf_runpath(const char *path, std::vector<std::string> &runpaths);

}  // namespace box::io

#endif  // BOX_IO_EXEC_UTIL_H
