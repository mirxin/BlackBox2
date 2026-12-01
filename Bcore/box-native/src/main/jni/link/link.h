#ifndef BOX_LINK_LINK_H
#define BOX_LINK_LINK_H

// link：访客进程与宿主 :black 进程之间的纯 native 通道。
//
// 纯 header 的协议部分（常量 / 定长结构 / 线格式编解码）由客户端 libvmpreload.so 与
// 服务端 libbmlink.so 各编译一份，不跨 DSO 共享可变符号：两个库可能同处一个进程
// （服务进程自己也是普通应用进程），共享可变全局会让两边互相踩。
//
// 传输层只有一套：AF_UNIX SOCK_SEQPACKET 抽象命名空间，地址仅由 uid 推导
// （\0blackbox.link.<uid>），不依赖任何环境变量。
//
// 为什么没有 binder：native 侧要当服务端得先拿到 AIBinder*，而拿它只有
// AIBinder_fromJavaBinder（需要 ART）或 servicemanager 注册（应用域没有那个 SELinux
// 权限）两条路；binder 句柄不能经 SCM_RIGHTS 传递，fork 继承的 /dev/binder 也因
// binder_proc 是 per-open 而不可复用。所以纯 native 进程（ProcessBuilder 起的
// ls/sh/toybox，进程里根本没有 ART）永远拿不到第一个 AIBinder —— 这正是 link 存在的
// 场景，控制面因此统一走 socket。

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "config/config.h"

namespace box {

class Link {
public:
    // ------------------------------------------------------------------
    // 协议（进程身份 / 运行时配置 / 事务码 / 线格式上限）
    // ------------------------------------------------------------------

    // 两端不一致直接拒绝注册，避免线格式漂移后互相解读错位。
    //   2：注册请求从 "hasIdentity + [ClientInfo]" 改为单个 vpid，回包在 RemoteConfig
    //      之前追加解析好的 ClientInfo。
    //   3：注册回包里的隐藏名单升级成完整的框架配置（LibrarySets 四份表）。
    //   4：ClientInfo 精简（去掉与 vuid 恒等的 uid、以及可推导的 baseVUid，新增
    //      parentVpid），注册请求增加「报的是自己的还是父进程的 vpid」标志。
    static constexpr int32_t kProtocolVersion = 4;

    // 「没有父进程」的 parentVpid：由宿主 stub 直接拉起的虚拟应用主进程一律是它。
    static constexpr int32_t kRootParentVpid = -1;

    // 事务码。方向由「谁发起」决定，同一个码在两个方向上含义一致。
    enum SockCode : uint32_t {
        // 客户端 → 服务端，连接后的第一条消息。
        //   in : i32 version, i32 vpid, i32 isChild
        //   out: i32 result, ClientInfo, i32 hasSets, RemoteConfig, [LibrarySets]
        //
        // vpid 是身份键，含义由 isChild 决定：
        //   * isChild == 0：本进程自己的 vpid（虚拟应用主进程，由
        //     VMCore.native_setVpid 从 clientconfig 拿到），service 据此查
        //     ProcessRecord 并回发完整 clientconfig。
        //   * isChild == 1：本进程父进程的 vpid（exec 继承的 BOX_VPID）。它自己还没有
        //     vpid，service 查父记录、从子进程池分配一个新 vpid、登记子孙记录，回包里
        //     的 vpid / parentVpid 才是分配结果。
        //
        // 配置与名单刻意随这条回包一起返回：本函数跑在对端连接的读线程上，注册成功后
        // 再发同步请求没人会读回包（必然等满超时）。
        kSockRegister = 1,
        // 双向。in: i32 functionId, byte[] payload  out: i32 status, byte[] reply
        kSockInvoke = 4,
        // 服务端 → 客户端。in: (空)  out: i32 result
        kSockQuit = 5,
        // 服务端 → 客户端。in: string[] libraries  out: i32 result, i32 appliedCount
        kSockSetHiddenLibraries = 6,
        // 服务端 → 客户端。in: RemoteConfig  out: i32 result
        kSockSetClientConfig = 7,
        // 双向。in: (空)  out: (空)。附带 SCM_RIGHTS 传一个共享内存 fd：发送方把自己
        // 要写的区域交给对方只读映射。
        kSockAttachRegion = 8,
        // 服务端 → 客户端。in: LibrarySets  out: i32 result, i32 appliedCount
        // 与 kSockSetHiddenLibraries 的区别：那条只换「隐藏」一份表，本条换整份配置。
        kSockSetLibrarySets = 9,
        // 回复消息专用（socket 内部使用），业务不直接发。
        kSockReply = 0,
    };

    // 负数一律是错误，非负按各自语义解释。
    enum ResultCode : int32_t {
        kOk = 0,
        kErrUnavailable = -1,
        kErrBadArgument = -2,
        kErrTooLarge = -3,
        kErrRemote = -4,
        kErrPermission = -5,
        kErrVersion = -6,
    };

    // 线格式的硬上限。跨进程缓冲区，必须先本地卡住长度再接。
    static constexpr size_t kMaxProcessName = 128;
    static constexpr size_t kMaxPackageName = 256;
    static constexpr size_t kMaxPrefix = 512;

    // LibrarySets 线上格式的 presence 位：置位的桶才带一份 string[]，未置位表示
    // 「这一桶不下发、对端保持当前值」。
    static constexpr int32_t kLibrarySetHidden = 1 << 0;
    static constexpr int32_t kLibrarySetSelf = 1 << 1;
    static constexpr int32_t kLibrarySetShim = 1 << 2;
    static constexpr int32_t kLibrarySetDirectories = 1 << 3;

    static constexpr size_t kMaxHiddenLibraries = 64;
    static constexpr size_t kMaxOwnedDirectories = 16;
    static constexpr size_t kMaxDirectoryLength = 512;
    static constexpr size_t kMaxLibraryName = 128;
    static constexpr size_t kMaxWireString = 1024;
    static constexpr size_t kMaxRegisteredClients = 512;

    // 单次函数调用的载荷上限。
    static constexpr size_t kMaxPayload = 64 * 1024;

    // 消息体超过这个长度就走共享内存（数据面），否则内联在 socket 消息里。内联永远
    // 可用：共享内存建不起来时只是退回全内联，不会失败。
    static constexpr size_t kInlineLimit = 1024;

    // 进程身份。字段顺序即线格式顺序，读写必须严格对称。
    struct ClientInfo {
        int32_t pid = 0;
        int32_t vpid = 0;
        // 虚拟应用主进程没有父进程，这里必须是 kRootParentVpid。
        int32_t parentVpid = kRootParentVpid;
        int32_t vuid = 0;
        int32_t userId = 0;
        char packageName[kMaxPackageName] = {};
        char processName[kMaxProcessName] = {};
    };

    // 服务端下发到子进程的运行时配置。ClientInfo 是"我是谁"，RemoteConfig 是"你该
    // 按什么参数工作"（io 重定向根、宿主包名等）。
    struct RemoteConfig {
        int32_t userId = 0;
        int32_t vpid = 0;
        char packageName[kMaxPackageName] = {};
        char internalPrefix[kMaxPrefix] = {};
        char externalPrefix[kMaxPrefix] = {};
        char hostPackage[kMaxPackageName] = {};
    };

    // 有长度上限的字符串拷贝。源不是 C 字符串（例如从环境变量里切出来的字段，后面
    // 紧接下一个字段）时用 _span 版。
    static void copy_truncated_span(char *destination, size_t size, const char *source,
                                   size_t source_length) {
        if (destination == nullptr || size == 0) {
            return;
        }
        if (source == nullptr) {
            destination[0] = '\0';
            return;
        }
        size_t length = source_length;
        if (length >= size) {
            length = size - 1;
        }
        memcpy(destination, source, length);
        destination[length] = '\0';
    }

    static void copy_truncated(char *destination, size_t size, const char *source) {
        if (source == nullptr) {
            copy_truncated_span(destination, size, nullptr, 0);
            return;
        }
        copy_truncated_span(destination, size, source, strlen(source));
    }

    // ------------------------------------------------------------------
    // socket 传输层的字节流编解码（纯 header，两端各编译一份）
    // ------------------------------------------------------------------
    //
    // 不能用 Parcel：它的布局平台私有还带 binder 对象，marshal 不成字节流。这里只做
    // 最朴素的小端定长 / 长度前缀编码，字段顺序与上面的结构体一一对应。
    class Wire {
    public:
        class Writer {
        public:
            void i32(int32_t value) {
                const uint32_t bits = static_cast<uint32_t>(value);
                buffer_.push_back(static_cast<uint8_t>(bits & 0xFF));
                buffer_.push_back(static_cast<uint8_t>((bits >> 8) & 0xFF));
                buffer_.push_back(static_cast<uint8_t>((bits >> 16) & 0xFF));
                buffer_.push_back(static_cast<uint8_t>((bits >> 24) & 0xFF));
            }

            // nullptr 写成 -1，读侧还原成空串。
            void string(const char *value) {
                if (value == nullptr) {
                    i32(-1);
                    return;
                }
                string(value, strlen(value));
            }

            void string(const char *value, size_t length) {
                i32(static_cast<int32_t>(length));
                buffer_.insert(buffer_.end(), value, value + length);
            }

            void strings(const std::vector<std::string> &values) {
                i32(static_cast<int32_t>(values.size()));
                for (const std::string &value : values) {
                    string(value.c_str(), value.size());
                }
            }

            void bytes(const uint8_t *data, size_t size) {
                i32(static_cast<int32_t>(size));
                if (data != nullptr && size > 0) {
                    buffer_.insert(buffer_.end(), data, data + size);
                }
            }

            void bytes(const std::vector<uint8_t> &value) { bytes(value.data(), value.size()); }

            void client_info(const ClientInfo &info) {
                i32(info.pid);
                i32(info.vpid);
                i32(info.parentVpid);
                i32(info.vuid);
                i32(info.userId);
                string(info.packageName);
                string(info.processName);
            }

            void remote_config(const RemoteConfig &config) {
                i32(config.userId);
                i32(config.vpid);
                string(config.packageName);
                string(config.internalPrefix);
                string(config.externalPrefix);
                string(config.hostPackage);
            }

            // 先写 presence 掩码，只写带标志的表：没有标志 = 这一桶保持调用方当前值，
            // 有标志且为空 = 显式清空。两者必须能区分，否则一次「只下发隐藏名单」会把
            // 对端的自身库表 / shim 表清空，PLT 腿随即开始给自己打补丁。
            void library_sets(const Config::LibrarySets &sets) {
                int32_t mask = 0;
                if (sets.has_hidden) {
                    mask |= kLibrarySetHidden;
                }
                if (sets.has_self) {
                    mask |= kLibrarySetSelf;
                }
                if (sets.has_shim) {
                    mask |= kLibrarySetShim;
                }
                if (sets.has_directories) {
                    mask |= kLibrarySetDirectories;
                }
                i32(mask);
                if (sets.has_hidden) {
                    strings(sets.hidden);
                }
                if (sets.has_self) {
                    strings(sets.self);
                }
                if (sets.has_shim) {
                    strings(sets.shim);
                }
                if (sets.has_directories) {
                    strings(sets.directories);
                }
            }

            // SOCK_SEQPACKET 自带消息边界，不需要总长度字段。
            void code(uint32_t value) { i32(static_cast<int32_t>(value)); }

            std::vector<uint8_t> &data() { return buffer_; }

        private:
            std::vector<uint8_t> buffer_;
        };

        // 解析失败后 ok_ 变 false，后续调用立即返回 false —— 调用方只在最后检查一次。
        class Reader {
        public:
            Reader(const uint8_t *data, size_t size) : data_(data), size_(size) {}

            bool i32(int32_t *out) {
                const uint8_t *raw = nullptr;
                if (out == nullptr || !take(4, &raw)) {
                    return false;
                }
                const uint32_t bits = static_cast<uint32_t>(raw[0]) |
                                      (static_cast<uint32_t>(raw[1]) << 8) |
                                      (static_cast<uint32_t>(raw[2]) << 16) |
                                      (static_cast<uint32_t>(raw[3]) << 24);
                *out = static_cast<int32_t>(bits);
                return true;
            }

            bool string(std::string *out, size_t capacity = kMaxWireString) {
                int32_t length = 0;
                if (out == nullptr || !i32(&length)) {
                    return false;
                }
                if (length < 0) {
                    out->clear();
                    return true;
                }
                if (static_cast<size_t>(length) > capacity) {
                    return fail();
                }
                const uint8_t *raw = nullptr;
                if (!take(static_cast<size_t>(length), &raw)) {
                    return false;
                }
                out->assign(reinterpret_cast<const char *>(raw), static_cast<size_t>(length));
                return true;
            }

            bool string_into(char *out, size_t capacity) {
                std::string value;
                if (!string(&value)) {
                    return false;
                }
                copy_truncated(out, capacity, value.c_str());
                return true;
            }

            bool strings(std::vector<std::string> *out,
                         size_t max_count = kMaxHiddenLibraries,
                         size_t max_length = kMaxLibraryName) {
                int32_t count = 0;
                if (out == nullptr || !i32(&count)) {
                    return false;
                }
                if (count < 0) {
                    out->clear();
                    return true;
                }
                if (static_cast<size_t>(count) > max_count) {
                    return fail();
                }
                out->clear();
                out->reserve(static_cast<size_t>(count));
                for (int32_t i = 0; i < count; ++i) {
                    std::string element;
                    if (!string(&element, max_length)) {
                        return false;
                    }
                    out->push_back(std::move(element));
                }
                return true;
            }

            bool bytes(std::vector<uint8_t> *out, size_t max_size = kMaxPayload) {
                int32_t length = 0;
                if (out == nullptr || !i32(&length)) {
                    return false;
                }
                if (length <= 0) {
                    out->clear();
                    return length == 0 || ok_;
                }
                if (static_cast<size_t>(length) > max_size) {
                    return fail();
                }
                const uint8_t *raw = nullptr;
                if (!take(static_cast<size_t>(length), &raw)) {
                    return false;
                }
                out->assign(raw, raw + length);
                return true;
            }

            bool client_info(ClientInfo *info) {
                if (info == nullptr) {
                    return fail();
                }
                return i32(&info->pid) && i32(&info->vpid) && i32(&info->parentVpid) &&
                       i32(&info->vuid) && i32(&info->userId) &&
                       string_into(info->packageName, sizeof(info->packageName)) &&
                       string_into(info->processName, sizeof(info->processName));
            }

            bool remote_config(RemoteConfig *config) {
                if (config == nullptr) {
                    return fail();
                }
                return i32(&config->userId) && i32(&config->vpid) &&
                       string_into(config->packageName, sizeof(config->packageName)) &&
                       string_into(config->internalPrefix, sizeof(config->internalPrefix)) &&
                       string_into(config->externalPrefix, sizeof(config->externalPrefix)) &&
                       string_into(config->hostPackage, sizeof(config->hostPackage));
            }

            // 与 Writer::library_sets 严格对称。任一表超限立即失败（不截断）。
            bool library_sets(Config::LibrarySets *sets) {
                if (sets == nullptr) {
                    return fail();
                }
                int32_t mask = 0;
                if (!i32(&mask)) {
                    return false;
                }
                // 收到就代表「显式整份替换」，哪怕是空表。
                sets->has_hidden = (mask & kLibrarySetHidden) != 0;
                sets->has_self = (mask & kLibrarySetSelf) != 0;
                sets->has_shim = (mask & kLibrarySetShim) != 0;
                sets->has_directories = (mask & kLibrarySetDirectories) != 0;

                if ((sets->has_hidden &&
                     !strings(&sets->hidden, kMaxHiddenLibraries, kMaxLibraryName)) ||
                    (sets->has_self && !strings(&sets->self, kMaxHiddenLibraries, kMaxLibraryName)) ||
                    (sets->has_shim && !strings(&sets->shim, kMaxHiddenLibraries, kMaxLibraryName)) ||
                    (sets->has_directories &&
                     !strings(&sets->directories, kMaxOwnedDirectories, kMaxDirectoryLength))) {
                    return fail();
                }
                return ok_;
            }

            bool code(uint32_t *out) {
                int32_t value = 0;
                if (out == nullptr || !i32(&value)) {
                    return false;
                }
                *out = static_cast<uint32_t>(value);
                return true;
            }

        private:
            bool fail() {
                ok_ = false;
                return false;
            }

            bool take(size_t length, const uint8_t **out) {
                if (!ok_) {
                    return false;
                }
                if (length == 0) {
                    *out = data_ + position_;
                    return true;
                }
                if (position_ + length > size_) {
                    return fail();
                }
                *out = data_ + position_;
                position_ += length;
                return true;
            }

            const uint8_t *data_ = nullptr;
            size_t size_ = 0;
            size_t position_ = 0;
            bool ok_ = true;
        };
    };

    // ------------------------------------------------------------------
    // 共享内存数据面
    // ------------------------------------------------------------------
    //
    // 控制面（谁注册了、要隐藏哪些 so、谁该退出）走 socket 就够了，那些消息都很小。
    // 数据面（双向函数调用的载荷）能到 64KB，走 socket 意味着两次内核拷贝；这里改成
    // 发送方把载荷写进一块匿名共享内存的环形缓冲，socket 上只发一个"去环形缓冲取
    // length 字节"的小消息，接收方直接在自己的映射里读。
    //
    // 每个方向一条 SPSC 环：所有者只写、对端只读，用 head/tail 两个自由递增计数器
    // 同步。单生产者单消费者既不需要锁也不需要 PTHREAD_PROCESS_SHARED 互斥量
    // （bionic 的 robust mutex 在低版本上是坑）。
    //
    // fd 通过 SCM_RIGHTS 随 kSockAttachRegion 传出（unix socket 支持传 fd，binder
    // 不支持 —— 这也是数据面必须挂在 socket 上的原因）。
    class Shm {
    public:
        // 必须是 2 的幂。两端编译自同一份头文件所以不需要协商；改这个值必须同时抬
        // kProtocolVersion。
        static constexpr size_t kRegionCapacity = 256 * 1024;
        // 头部单独占一页，数据区紧跟其后，方便两端用同一套偏移计算。
        static constexpr size_t kRegionHeaderSize = 4096;
        static constexpr size_t kRegionSize = kRegionHeaderSize + kRegionCapacity;
        // 单条记录上限（长度前缀占 4 字节）。
        static constexpr size_t kRegionMaxRecord = kRegionCapacity - 4;

        struct Region;

        // 创建本端发送区（可写）。nullptr 表示当前环境不支持共享内存。
        static Region *create();

        // 映射对端交给我们的发送区。成功时接管 fd 并立刻关闭它（映射自己持有引用），
        // 失败时不碰 fd，由调用方 close —— 两边都关会对同一编号关两次。
        static Region *attach(int fd);

        static void destroy(Region *region);

        // 只有 create() 出来的区域有 fd，用于 SCM_RIGHTS 传递。
        static int fd_of(Region *region);

        // 生产者：写一条记录。空间不足返回 false（调用方应退回内联）。
        static bool write_record(Region *region, const uint8_t *data, size_t size);

        // 消费者：取一条记录（先进先出）。
        static bool read_record(Region *region, std::vector<uint8_t> *out);
    };

    // ------------------------------------------------------------------
    // 传输层：AF_UNIX / SOCK_SEQPACKET 抽象命名空间
    // ------------------------------------------------------------------
    //
    // 为什么不用 binder / socketpair：libvmpreload.so 会被 LD_PRELOAD 进访客进程及其
    // 所有子孙进程，其中大量进程（ProcessBuilder 起的 ls/sh/toybox）根本没有 ART，
    // 也不走任何 Java 代码，需要 ART 引路的通道覆盖不到它们；纯 native 进程也拿不到
    // 第一个 AIBinder（见文件头）。所以：
    //   * 地址只由 getuid() 推导，抽象命名空间不落文件系统、不需要环境变量，同 uid 的
    //     进程天然能找对地方；
    //   * 服务端用 SO_PEERCRED 拿内核给出的 pid/uid，再问宿主注册的解析器（或沿
    //     /proc/<pid>/stat 的 ppid 往上找已注册的祖先），把 native 子进程挂到正确的
    //     ClientInfo / RemoteConfig 下（ls 因此也能拿到正确的目录前缀）；
    //   * 消息是长度自描述的小端字节流，双向 request/reply，支持服务端主动下发
    //     （自杀 / 名单 / 配置）与反向函数调用，可附带一个 fd（SCM_RIGHTS）。
    class Sock {
    public:
        // 回复消息专用的事务码：回复统一用它 + requestId 关联，这样同一条连接上可以
        // 并发收发。
        static constexpr uint32_t kReplyCode = 0;

        // 一条消息的处理回调。body 是去掉 (code, requestId) 之后的负载；返回 true 时
        // 若 reply 非空则为回包内容。peer_pid 是本条连接的对端 pid（内核可信）。
        //
        // fd 是随消息经 SCM_RIGHTS 传过来的描述符（共享内存数据面用），没有则为 -1。
        // 收到 fd 时所有权归回调：要么自己 close，要么交给 Shm::attach（它映射完就会
        // close）。回调返回 false 时由本层负责关闭它。
        using Dispatch = bool (*)(int32_t peer_pid, uint32_t code, const uint8_t *body,
                                  size_t size, int fd, std::vector<uint8_t> *reply);

        // 对端断开时回调（服务端用它清理注册表）。可为 nullptr。
        using PeerGone = void (*)(int32_t peer_pid);

        // 注册成功后的回调：service 按 vpid 下发的完整身份 + 运行期配置 + 框架自有
        // native 制品名单。本进程从 preload 起就要按它过滤 /proc/self/maps，所以由
        // 实现方应用，socket 层不关心这些模块的存在。在后台线程里执行，实现必须无锁、
        // 不做阻塞调用。可为 nullptr。
        using Registered = void (*)(const ClientInfo &info, const RemoteConfig &config,
                                    const Config::LibrarySets &library_sets);

        // 启动后台连接线程，立即返回。连不上就按退避重试，直到进程消失。返回 false
        // 只表示线程没起来。重复调用是幂等的。
        //
        // seed 里只需要 vpid（pid 由实现补齐），身份与配置全部由 service 按 vpid 下发。
        // report_as_child 决定 seed.vpid 的语义：
        //   * false —— 本进程自己的 vpid，service 按它查 ProcessRecord；
        //   * true  —— 父进程的 vpid，service 会新分配一个并登记子孙记录，分配结果放
        //     在回包里。注册成功后标志自动落回 false。
        static bool client_start(const ClientInfo &seed, bool report_as_child, Dispatch dispatch,
                                 Registered on_registered);

        // 阻塞等待首次 clientconfig 下发（on_registered 已执行完毕）。返回 false 表示
        // 超时或对端拒绝，调用方应降级继续（不能让进程永久卡住）。
        static bool client_wait_for_first_config(int timeout_ms);

        static bool client_connected();

        // 同步请求。reply 可为 nullptr。失败 / 超时返回 false。
        static bool client_request(uint32_t code, const std::vector<uint8_t> &body,
                                   std::vector<uint8_t> *reply, int timeout_ms = 800);

        // 随消息把一个 fd 交给对端（SCM_RIGHTS）。成功后 fd 仍归调用方，需要自己
        // close。用于共享内存数据面上报自己的发送区。
        static bool client_send_fd(uint32_t code, const std::vector<uint8_t> &body, int fd,
                                   std::vector<uint8_t> *reply, int timeout_ms = 800);

        // 在抽象命名空间 \0blackbox.link.<uid> 上监听。幂等。dispatch 为空或监听失败
        // 返回 false。
        static bool server_start(uint32_t uid, Dispatch dispatch);

        static void server_stop();

        static void server_set_peer_gone(PeerGone callback);

        static bool server_has_peer(int32_t pid);

        // 向一个已注册的连接发起同步请求。对端不存在 / 超时返回 false。
        static bool server_request(int32_t pid, uint32_t code,
                                   const std::vector<uint8_t> &body,
                                   std::vector<uint8_t> *reply, int timeout_ms = 800);

        // 同上，但随消息附带一个 fd（SCM_RIGHTS）。fd 仍归调用方。
        static bool server_send_fd(int32_t pid, uint32_t code, const std::vector<uint8_t> &body,
                                   int fd, std::vector<uint8_t> *reply,
                                   int timeout_ms = 800);
    };

    // ------------------------------------------------------------------
    // 通用「互相调用对方 native 函数」的函数表
    // ------------------------------------------------------------------
    //
    // 两端各有一份（进程私有）：子进程注册自己的函数，服务进程通过 link 通道用
    // functionId 调用，反之亦然。函数表本身不跨进程共享 —— 跨进程只传 functionId 与
    // 一段不透明字节，语义由两侧注册的 handler 约定（同一份 .so 的两个实例，
    // 序列化格式留给业务自己定比固定一套 Parcel 语义更灵活）。

    // handler 在对端的 socket 读线程上同步执行，必须满足：可重入（同一函数可能被
    // 并发调用）、不阻塞（占住读线程会让整条连接上的请求超时）、不抛异常（跨不了
    // C ABI）。返回 false 表示执行失败，reply 内容被丢弃。
    using Handler = bool (*)(const uint8_t *data, size_t size, std::vector<uint8_t> *reply);

    // 重复注册同一个 functionId 会覆盖旧 handler，返回 true 表示是覆盖。
    static bool register_handler(int32_t function_id, Handler handler);

    // 分发。找不到 handler 返回 false；handler 返回 false 时 reply 被清空。
    static bool dispatch_handler(int32_t function_id, const uint8_t *data, size_t size,
                                 std::vector<uint8_t> *reply);

    // ------------------------------------------------------------------
    // 访客进程端点（libvmpreload.so）
    // ------------------------------------------------------------------
    //
    // 生命周期：preload 构造函数里（Java 可能根本不存在）就启动连接线程，凭
    // BOX_VPID 向宿主 :black 进程注册；link 是 preload 的首位模块，会阻塞到 service
    // 按 vpid 下发 clientconfig 为止，之后才继续 hide/io/syscall。这里没有任何 JNI、
    // 没有 Java 参与的路径 —— 那正是本模块存在的理由。

    // preload 模块入口：读 BOX_VPID，注册并阻塞等待 clientconfig。
    static void preload_init();

    // 告诉本进程自己的 vpid，并按需同步注册 + 等待 clientconfig。给 ART 进程用：
    // zygote fork 出来的进程没有 BOX_VPID，Java 侧拿到 ClientConfig 后调
    // VMCore.native_setVpid(vpid) 补上。返回 false 表示注册失败或等配置超时。
    static bool set_vpid(int32_t vpid, bool wait_for_config);

    // 主动调用服务端注册的函数（配合 register_handler）。reply 可为 nullptr。
    static bool client_invoke_service(int32_t function_id, const uint8_t *data, size_t size,
                                      std::vector<uint8_t> *reply);

    // ------------------------------------------------------------------
    // 运行期可下发的框架自有 native 制品名单
    // ------------------------------------------------------------------
    //
    // hide 模块在 preload 阶段已经装好 /proc/self/maps 行过滤与 dl_iterate_phdr 过滤，
    // 这里把服务进程下发的名单发布进 Config 并把两个挂点接上 —— 于是不必重编、也不必
    // 重启访客进程就能隐藏新库。名单只有一个存放点（Config 的不可变快照）。
    //
    // 覆盖式设置隐藏名单（不是追加，避免历次下发累积成不可回收的集合），其余三份表
    // 保持当前值。返回实际生效的条目数；0 表示 hide 模块没装上行过滤器（名单仍被
    // 记录下来供诊断）。
    static size_t set_hidden_libraries(const std::vector<std::string> &libraries);

    // 覆盖式设置整份框架配置（四份表一起，注册回包与 kSockSetLibrarySets 用）。
    // 返回值语义同上（隐藏条目数）。
    static size_t set_library_sets(const Config::LibrarySets &sets);
};

}  // namespace box

#endif  // BOX_LINK_LINK_H
