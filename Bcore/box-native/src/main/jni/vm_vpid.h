#ifndef BOX_VM_VPID_H
#define BOX_VM_VPID_H

#include <cstdint>

// 引导期唯一的身份变量。
//
// libvmpreload.so 需要的所有配置（目录前缀 / user id / 宿主包名 / 隐藏名单）一律由
// 宿主 :black 进程的 link service 按 vpid 下发（见 link_service / clientconfig），
// 因此 exec 出去的进程只需要知道父进程的 vpid —— 一个十进制整数。
//
//   * exec_env.cpp 在 fork/exec 子进程时把它写进 envp；
//   * preload.cpp 的构造函数与 link_client 读它来判定"这是一个虚拟进程"并注册；
//   * 它是 link 注册请求里的身份键：读到它的进程把自己当作子进程上报父 vpid，
//     由 service 现分配一个属于它的 vpid（见 link_protocol.h 的 isChild）。
//
// 值 -1 表示"未知"（宿主进程、zygote fork 出来的还没有身份的进程等）。
namespace box {

inline constexpr const char *kVpidEnvName = "BOX_VPID";
inline constexpr int32_t kVpidUnknown = -1;

}  // namespace box

#endif  // BOX_VM_VPID_H
