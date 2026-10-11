#ifndef BOX_FATAL_FATAL_INIT_H
#define BOX_FATAL_FATAL_INIT_H

// 致命信号诊断模块。
//
// 背景：访客进程被 SIGBUS/SIGSEGV 等信号打死时，AMS 只会给出
// "reason=SIGNALED status=7(SIGBUS)"，而游戏自带的 ACE 反外挂会先用
// prctl(PR_SET_DUMPABLE, 0) 关掉 tombstone，于是既没有 debuggerd 崩溃日志，
// 也没有 ApplicationExitInfo 的 trace（getTraceInputStream() 返回 null），
// 现场完全不知道是哪条指令、哪个映射出的问题。
//
// 本模块在访客进程里（用 libc 自身的 sigaction，绕过 libsigchain 的信号链）把自己
// 装成内核处理者，并由守卫线程持续抢回被覆盖的位置；信号真正打死进程前，把
// signo / si_code / fault 地址 / 所属映射 / 崩溃线程 / 回溯写进 logcat，随后再把
// 原本的处理者链回去，行为与未安装时一致。
//
// 只在 stub 进程（cmdline 以 ":p<数字>" 结尾）里生效，避免影响宿主主进程。
namespace box::fatal {

// preload 阶段入口，幂等。
void preload_init();

}  // namespace box::fatal

#endif  // BOX_FATAL_FATAL_INIT_H
