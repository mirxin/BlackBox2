#ifndef BOX_LINK_LINK_CLIENT_H
#define BOX_LINK_LINK_CLIENT_H

// 子进程侧的 link 端点。
//
// 生命周期：
//   1. preload 的构造函数里（libvmpreload.so 被加载的那一刻，Java 可能根本不存在）
//      就启动后台连接线程，向宿主 :black 进程注册自己；
//   2. 服务端用 SO_PEERCRED 拿内核给出的 pid，问宿主注册的解析器弄清这个 pid 属于
//      哪个虚拟应用、该用哪套目录前缀，然后在注册回包里带上 RemoteConfig 与需要
//      隐藏的 so 名单；
//   3. 之后服务端可以随时下发：自杀 / 隐藏 so 名单 / ClientConfig / 调业务注册的
//      native 函数；子进程也可以反向调用服务端（client_invoke_service）。
//
// 这里没有任何 JNI、没有 Java 参与的路径 —— 那正是本模块存在的理由：访客用
// ProcessBuilder 起的 `ls -la /` 里没有 ART，走不到任何 Java 代码。
//
// 进程身份（包名 / vuid / userId）由服务端按 pid 解析，客户端只需要上报"我是谁"
// 的可选提示；exec 出来的系统程序连提示都没有，靠祖先链归属。

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "link_protocol.h"

namespace box::link
{

    // preload 模块入口（在 libvmpreload.so 的构造函数里被调用）：
    // 应用环境变量里预设的隐藏名单，然后启动 socket 传输层。
    //
    // 顺序有讲究：先应用 BOX_LINK_HIDDEN 让 /proc/self/maps 的视图立刻干净，服务端
    // 连上之后再用权威名单覆盖它。这就是"削弱环境变量传参"的落点 —— 环境变量只是
    // 首帧的过渡值，不是必需路径。
    void preload_init();

    // 主动调用服务端注册的函数（配合 link_registry 的 register_handler 使用）。
    // 这是「互相调用对方函数」里反方向的那一半；服务端调本进程用
    // service_invoke_client。reply 可为 nullptr。
    bool client_invoke_service(int32_t function_id, const uint8_t *data, size_t size,
                               std::vector<uint8_t> *reply);

} // namespace box::link

#endif // BOX_LINK_LINK_CLIENT_H
