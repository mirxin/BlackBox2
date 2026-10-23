#ifndef BOX_CRC_IMAGE_H
#define BOX_CRC_IMAGE_H

#include <cstddef>
#include <cstdint>

// libc CRC 绕过模块的“磁盘镜像”层。
//
// 目标不是伪造 /proc/self/maps，也不是再造一份可执行的 libc 影子映射，而是：
// 进程内对自身内存的每一次读取（read(/proc/self/mem)、pread64、process_vm_readv、
// ptrace PEEK），在返回给调用方之前，把落在“只读 PT_LOAD”里的字节替换成磁盘文件
// 里的原始字节。
//
// 为什么这样是安全的：
//   - 进程内自读只有这几条系统调用入口，全部在函数级拦截，不碰 ELF、link_map、
//     DT_DEBUG、r_debug，也不改任何映射的地址与权限；
//   - 只读段（r--p / r-xp）在正常运行中与磁盘内容一致（libc 是 PIC，不需要文本
//     重定位），所以“磁盘字节”就是“未被 hook 时的内存字节”；
//   - 可写段（rw-p，含 .got/.data）运行期本来就和磁盘不同，不参与替换，
//     避免把合法的重定位结果改成错误值。
namespace box::crc {

// 解析所有目标模块（BOX_CRC_MODULES，默认 libc.so,libart.so）的磁盘文件，
// 为其中每个“可读且不可写”的 PT_LOAD 建立 虚拟地址 -> 文件偏移 的索引。
//
// 只在安装阶段调用一次；内部全部使用裸系统调用，避免被 io 模块的路径重定向
// 与本模块自身后续安装的 hook 影响。返回建立的区间数量。
size_t prepare_images();

// 已建立的区间数量；0 表示没有可替换的镜像（此时 sanitize 是空操作）。
size_t image_range_count();

// [address, address+length) 是否与任一镜像区间相交。
//
// 读热路径上先用它做一次廉价预判（二分查找，不分配、不加锁、不发系统调用），
// 只有命中时才有必要去确认“这个 fd 到底是不是 /proc/<pid>/mem”。
bool touches_image(uintptr_t address, size_t length);

// 把 [address, address+length) 这段“刚读出来的进程内存”改写为磁盘镜像内容。
// 不在任何镜像区间内的字节保持原样。要求 prepare_images() 已返回且期间无并发写。
void sanitize_memory(uintptr_t address, void *buffer, size_t length);

}  // namespace box::crc

#endif  // BOX_CRC_IMAGE_H
