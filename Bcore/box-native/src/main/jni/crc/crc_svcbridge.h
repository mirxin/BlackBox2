#ifndef BOX_CRC_SVCBRIDGE_H
#define BOX_CRC_SVCBRIDGE_H

namespace box::crc {

// 匿名 svc 跳板桥。
//
// 检测方可以完全不经过应用 so 里的 svc 站点：它自己 mmap 一页匿名内存，写入
//   orr x8, xzr, x6 ; svc #0 ; ret
// 再 mprotect 成 r-x，然后通过函数指针调用这页。这样 syscall 模块对 so 文本段
// 的插桩就完全看不到它的 openat/openat2/newfstatat。
//
// 唯一还能观察到它的时机，是它把跳板页从 rw 改成 r-x 的那次 mprotect：
//   - mprotect 的 svc 站点在检测方自己的 so 里，只要该 so 被扫描到就会被拦下；
//   - 回调里确认页首 12 字节正是上面那三条指令，就把页首改写成
//       ldr x16, #8 ; br x16 ; <gate 地址>
//     于是检测方之后每一次“raw svc”都会先进入 crc_syscall_gate。
//
// gate 里做两件事：
//   1. openat2/openat：目标是 libc 等模块的只读打开时，把路径换成 crc 镜像；
//   2. newfstatat(AT_EMPTY_PATH)/fstat：对镜像 fd 返回真实模块文件的 stat，
//      使“fd 身份 == 路径身份 == maps inode”的自洽校验通过。
//
// 同一套 openat/openat2/newfstatat/fstat 处理也注册成 svc 观察者，覆盖检测方
// 走“自己的内联 svc”（跳板页 mprotect 失败时的退路）的情况。
//
// 观察者只在上面的 mprotect / svc 站点确实被插桩时才生效，因此还起了一个自带
// 的巡检线程（install 时启动，见 crc_svcbridge.cpp 的 stub_watchdog_main）：
//   - sweep_anonymous_stubs()：直接枚举 maps 的匿名可执行小映射，按 12 字节特征
//     找出跳板页并改写，不依赖任何插桩时序；
//   - instrument_probe_modules()：自己扫应用 so 的可执行段，把 openat/openat2/
//     newfstatat/fstat/statx 站点装上 crc 自己的处理函数，不依赖 syscall 模块
//     的加载监听是否命中了这个 so。
//
// 安装失败（比如 mprotect 观察者注册失败）不影响原有逻辑，只是退回“不处理
// 匿名跳板”的行为。
bool install_svc_bridge();

bool svc_bridge_installed();

}  // namespace box::crc

#endif  // BOX_CRC_SVCBRIDGE_H
