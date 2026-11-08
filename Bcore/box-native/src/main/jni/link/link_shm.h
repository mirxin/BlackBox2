#ifndef BOX_LINK_LINK_SHM_H
#define BOX_LINK_LINK_SHM_H

// 共享内存数据面。
//
// 控制面（谁注册了、要隐藏哪些 so、谁该退出）走 socket 就够了 —— 那些消息都很小。
// 数据面（双向函数调用的载荷）可能到 64KB，走 socket 意味着两次内核拷贝加一次
// socket 缓冲区占用；这里改成：发送方把载荷写进一块匿名共享内存的环形缓冲，
// socket 上只发一个"去环形缓冲取 length 字节"的小消息，接收方直接在自己的映射里
// 读。
//
// 每个方向一条 SPSC 环（单生产者单消费者）：所有者只写、对端只读，用 head/tail
// 两个自由递增的计数器做同步。因为是单生产者单消费者，既不需要锁也不需要
// PTHREAD_PROCESS_SHARED 互斥量 —— bionic 的 robust mutex 在低版本上是坑。
//
// fd 通过 SCM_RIGHTS 随 kSockAttachRegion 消息传给对端（unix socket 支持传 fd，
// binder 不支持 —— 这也是数据面必须挂在 socket 上的原因）。
//
// 失败策略：共享内存建不起来（低版本没有 memfd、ashmem 也不可用）时调用方退回
// 全内联，功能不受影响，只是少了优化。

#include <cstddef>
#include <cstdint>
#include <vector>

namespace box::link::shm
{

    // 环形缓冲容量，必须是 2 的幂。两端编译自同一份头文件，所以不需要协商；
    // 改这个值必须同时抬 kProtocolVersion。
    constexpr size_t kRegionCapacity = 256 * 1024;

    // 头部单独占一页，数据区紧跟在后面，方便两端用同一套偏移计算。
    constexpr size_t kRegionHeaderSize = 4096;

    // 总映射长度。
    constexpr size_t kRegionSize = kRegionHeaderSize + kRegionCapacity;

    // 单条记录的上限（长度前缀占 4 字节）。
    constexpr size_t kRegionMaxRecord = kRegionCapacity - 4;

    struct Region;

    // 创建本端发送区（可写）。返回 nullptr 表示当前环境不支持共享内存。
    Region *create();

    // 映射对端交给我们的发送区。成功时接管 fd 并立刻关闭它（映射自己持有引用），
    // 失败时不碰 fd，由调用方 close —— 两边都关会对同一编号关两次。
    Region *attach(int fd);

    void destroy(Region *region);

    // 只有 create() 出来的区域有 fd，用于 SCM_RIGHTS 传递。
    int fd_of(Region *region);

    // 生产者：写一条记录。空间不足返回 false（调用方应退回内联）。
    bool write_record(Region *region, const uint8_t *data, size_t size);

    // 消费者：取一条记录（先进先出）。
    bool read_record(Region *region, std::vector<uint8_t> *out);

} // namespace box::link::shm

#endif // BOX_LINK_LINK_SHM_H
