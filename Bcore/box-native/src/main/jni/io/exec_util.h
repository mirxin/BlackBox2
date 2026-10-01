#ifndef BOX_IO_EXEC_UTIL_H
#define BOX_IO_EXEC_UTIL_H

#include <string>
#include <vector>

// exec 相关的“文件格式探测”工具。
//
// 这些信息被内核或动态链接器在进入 libc hook 之前就直接消费，因此必须在
// execve hook 里主动读出来再决定如何转发：
//   - shebang：内核据此 exec 解释器，解释器路径不会被任何 libc hook 看到；
//   - DT_RUNPATH/DT_RPATH：链接器直接走 syscall 打开依赖库，同样绕过 hook。
namespace box::io {

// 读取脚本首行的 shebang。成功时 interpreter 为解释器路径，argument 为可选的
// 单个参数（可能为空）。不是 "#!" 脚本时返回 false。
bool read_file_shebang(const char *path, std::string &interpreter, std::string &argument);

// 读取 ELF64 的 DT_RUNPATH（优先）或 DT_RPATH，并按 ':' 拆分。
// 非 ELF、只读失败、或没有 RUNPATH/RPATH 时返回 false。
bool read_elf_runpath(const char *path, std::vector<std::string> &runpaths);

}  // namespace box::io

#endif  // BOX_IO_EXEC_UTIL_H
