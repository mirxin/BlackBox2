#ifndef BOX_CRC_MEMREAD_H
#define BOX_CRC_MEMREAD_H

namespace box::crc {

// 安装“进程内自读”相关 hook：
//   - /proc/self/mem 的 read（通过 hide 模块的 read sink，未装 hide 时自己 hook read）
//   - pread64 / pread / preadv / preadv64 / readv
//   - process_vm_readv（仅当 pid == self）
//   - ptrace（仅 PTRACE_PEEKDATA / PTRACE_PEEKTEXT 且 pid == self）
//
// 要求 prepare_images() 已经建立好索引；否则什么都不做。
void install_memory_hooks();

bool memory_hooks_installed();

}  // namespace box::crc

#endif  // BOX_CRC_MEMREAD_H
