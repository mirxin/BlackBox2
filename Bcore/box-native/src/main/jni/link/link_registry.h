#ifndef BOX_LINK_LINK_REGISTRY_H
#define BOX_LINK_LINK_REGISTRY_H

// 通用「互相调用对方 native 函数」的函数表。
//
// 两端各有一份（进程私有）：子进程注册自己的函数，服务进程通过 link 通道用
// functionId 调用；服务进程同理，子进程可以反向调用它的函数。函数表本身不跨进程
// 共享 —— 跨进程只传 functionId 与一段不透明字节，语义由两侧注册的 handler 约定。
//
// 为什么用裸字节而不是结构化参数：调用方与被调用方通常是同一份代码的两个进程
// （同一个 .so 的两个实例），把序列化格式留给业务自己定，比在这里固定一套
// Parcel 语义更灵活，也不必每加一个函数就改协议。

#include <cstddef>
#include <cstdint>
#include <vector>

namespace box::link
{

    // handler 在对端的 socket 读线程上同步执行，必须满足：
    //   - 可重入（同一函数可能被并发调用）；
    //   - 不阻塞（一次调用占住该连接的读线程，阻塞会让整条连接上的请求超时）；
    //   - 不抛异常（跨不了 C ABI）。
    //
    // 返回 false 表示执行失败，reply 内容被丢弃。
    using Handler = bool (*)(const uint8_t *data, size_t size, std::vector<uint8_t> *reply);

    // 重复注册同一个 functionId 会覆盖旧 handler，返回 true 表示是覆盖。
    bool register_handler(int32_t function_id, Handler handler);

    // 分发。找不到 handler 返回 false；handler 返回 false 时 reply 被清空。
    bool dispatch_handler(int32_t function_id, const uint8_t *data, size_t size,
                          std::vector<uint8_t> *reply);

} // namespace box::link

#endif // BOX_LINK_LINK_REGISTRY_H
