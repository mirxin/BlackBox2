#ifndef BOX_VM_VPID_H
#define BOX_VM_VPID_H

#include <cstdint>

// 引导期唯一的身份变量。
//
// 以前 libvmpreload.so 要靠一堆环境变量（BOX_VM_PRELOAD / BOX_IO_* / BOX_HIDE_* /
// BOX_LINK_*）才能知道"我在哪个虚拟应用里、该用哪套目录前缀"。现在这些配置一律由
// 宿主 :black 进程的 link service 按 vpid 下发（见 link_service / clientconfig），
// 所以 exec 出去的进程只需要知道自己的 vpid —— 一个十进制整数。
//
//   * exec_env.cpp 在 fork/exec 子进程时把它写进 envp；
//   * preload.cpp 的构造函数与 link_client 读它来判定"这是一个虚拟进程"并注册；
//   * 它同时是 link 注册请求里唯一的身份键（service 据此发放 clientconfig）。
//
// 值 -1 表示"未知"（宿主进程、zygote fork 出来的还没有身份的进程等）。
namespace box {

constexpr const char *kVpidEnvName = "BOX_VPID";
constexpr int32_t kVpidUnknown = -1;

}  // namespace box

#endif  // BOX_VM_VPID_H
