#ifndef BOX_LINK_LINK_CLIENT_H
#define BOX_LINK_LINK_CLIENT_H

// 子进程侧的 link 端点。
//
// 生命周期：
//   1. preload 的构造函数里（libvmpreload.so 被加载的那一刻，Java 可能根本不存在）
//      就启动连接线程，凭 BOX_VPID 向宿主 :black 进程注册自己；preload 首位的 link
//      模块会阻塞到 service 按 vpid 下发 clientconfig 为止（目录前缀 / user id /
//      宿主包名 / 身份都在里面），之后才继续 hide/io/syscall。
//   2. service 用 SO_PEERCRED 拿内核 pid，再按请求里的 vpid 查 ProcessRecord，把
//      完整 clientconfig 与需要隐藏的 so 名单一起塞进注册回包；
//   3. 之后服务端可以随时下发：自杀 / 隐藏 so 名单 / ClientConfig / 调业务注册的
//      native 函数；子进程也可以反向调用服务端（client_invoke_service）。
//
// 这里没有任何 JNI、没有 Java 参与的路径 —— 那正是本模块存在的理由：访客用
// ProcessBuilder 起的 `ls -la /` 里没有 ART，走不到任何 Java 代码。
//
// 身份与配置全部由 service 按 vpid 下发，客户端不再自报包名 / vuid 之类的提示。

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "link_protocol.h"

namespace box::link
{

    // preload 模块入口（在 libvmpreload.so 的构造函数里被调用）：
    // 读 BOX_VPID，向 service 注册并阻塞等待 clientconfig，拿到后继续。
    void preload_init();

    // 告诉本进程自己的 vpid，并按需同步注册 + 等待 clientconfig。
    //
    // 这是给 ART 进程用的：zygote fork 出来的进程没有 BOX_VPID，Java 侧在
    // ClientConfig 到手后调 VMCore.native_setVpid(vpid) 补上。返回 false 表示注册失败或
    // （wait_for_config 时）等配置超时。
    bool set_vpid(int32_t vpid, bool wait_for_config);

    // 主动调用服务端注册的函数（配合 link_registry 的 register_handler 使用）。
    // 这是「互相调用对方函数」里反方向的那一半；服务端调本进程用
    // service_invoke_client。reply 可为 nullptr。
    bool client_invoke_service(int32_t function_id, const uint8_t *data, size_t size,
                               std::vector<uint8_t> *reply);

} // namespace box::link

#endif // BOX_LINK_LINK_CLIENT_H
