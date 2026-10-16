#ifndef BOX_QUIT_QUIT_H
#define BOX_QUIT_QUIT_H

#include <stddef.h>

// 终止广播（quit）。
//
// 背景：
//   有些访客进程非常顽固，宿主侧 Process.killProcess()/kill(SIGKILL) 后依然不消失
//   （被 ACE 拉起的守护子进程、exec 出来又脱离了 ppid 链的原生子进程……）。既然
//   libvmpreload.so 已经注入到宿主 + 每一个访客进程及其 exec 子进程，就不要在外面
//   猜“要杀谁”，而是让宿主管线进程把一条“自杀指令”广播给整棵进程树，收到指令的进程
//   自己在进程内触发一次空指针写 -> 必然以 native crash 收场。
//
// 为什么用信号当“调用”的载体：
//   - kill/sigqueue 是内核提供的唯一一个不需要目标进程配合、不需要目标进程健康、
//     也不依赖 Binder/Java 线程池是否还活着的进程间原语；即使目标线程卡死或
//     Binder 线程池已死，信号一样能送达。
//   - 实时信号（SIGRTMIN+n）+ sigqueue 可以携带一个整数负载（sival_int），
//     相当于一次带参数的“函数调用”，接收端用 magic 校验，避免误伤别人的实时信号。
//
// 只有信号是不够的：信号是“投递”，不是“调用”。目标进程可以把该信号屏蔽掉（只要有
// 一个线程不屏蔽就还能崩，但加固框架会成片屏蔽实时信号）、可以给它装 SIG_IGN，反外挂
// 也能换掉处理者；而 vApp exec 出的原生进程（`sleep 1000`、各类 daemon）恰恰是最可能
// 被加固/被剥离环境的那一批。因此这里再补一条**控制通道**：
//   - 每个被注入 libvmpreload.so 的进程在初始化时主动 connect() 宿主的 AF_UNIX 抽象
//     套接字（\0blackbox.quit.<uid>），然后阻塞在 recv() 上等命令；
//   - 宿主往这条连接里写一个 'Q'，目标进程就一定有线程会读到并就地崩溃——不经过信号
//     队列、不受信号屏蔽影响，这才是严格意义上的“主进程向子进程发送调用”；
//   - 连接由目标进程自己发起，所以“能连上”本身就是“本进程带着本库”的最强证据，
//     不再依赖 /proc/<pid>/environ 里的 BOX_VM_PRELOAD 标记（该标记会被清空/改写），
//     同时也顺带解决了“哪些 pid 才是访客”的识别问题（客户端自报 ppid，可构成进程树）。
// 两条路互为兜底：通道负责“一定崩”，信号负责“没连上的也必须死”。
//
// 只做“投递”，不做等待：广播是 fire-and-forget，宿主侧不做同步等待，避免卡住 AMS
// 回调线程。
namespace box::quit {

// 进程内触发空指针异常，保证以 native crash 打死当前进程。[[noreturn]]。
// 可在信号处理函数（异步信号安全上下文）里安全调用。
void crash_current_process();

// 在当前进程安装终止指令接收者（幂等），同时负责两件事：
//   1) 安装实时信号处理者（SIGRTMIN+6，负载 magic 0x424F584A）；
//   2) 建立控制通道：自己当服务端（宿主）或客户端（访客），二选一。
// 调用点：
//   - libvmpreload.so 构造函数（无条件，不依赖 BOX_VM_PRELOAD，见 preload.cpp）；
//   - 宿主/访客进程的 VMCore.initPreload() -> box::preload::run()（quit 模块 priority=5）。
void install_receiver();

// 宿主侧：把“自杀指令”广播给访客进程及其全部子进程，返回成功投递的进程数。
//
// extra_pids/count：宿主 Java 侧已知的访客进程 pid（ProcessRecord.pid），是**权威**目标：
//   只处理这些 pid 及其全部后代。为空时进入“全局模式”：以控制通道注册表（最可靠）
//   结合 /proc 扫描，把所有访客进程全部作为目标。
//
// 目标发现同时使用三条信息源：控制通道注册表（客户端自报 pid/ppid，跨 exec 也准确）、
// /proc 的 ppid 树、以及环境标记/cwd 兜底。
//
// 两种模式都会额外处理“孤儿访客进程”：已被 reparent 到 init(1) 的守护子进程不在任何
// 种子的子孙链上，只能靠 /proc 扫描 + 标记判定捞回来——这类进程恰恰是常规 kill 打不死的。
//
// 广播结束后会安排一次延迟 SIGKILL 兜底清扫：优先让目标进程“自己崩”，只收割确实没崩掉的。
int broadcast(const int *extra_pids, size_t count);

}  // namespace box::quit

// 兼容旧调用点的 C 入口（真正的实现）。
extern "C" [[noreturn]] void box_quit_crash_current_process();

#endif  // BOX_QUIT_QUIT_H
