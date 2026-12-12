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

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "common/containers.h"
#include "config/config.h"

#ifdef __cplusplus
extern "C" {
#endif

// ------------------------------------------------------------------
// 协议（进程身份 / 运行时配置 / 事务码 / 线格式上限）
// ------------------------------------------------------------------

// 两端不一致直接拒绝注册，避免线格式漂移后互相解读错位。
//   2：注册请求从 "hasIdentity + [ClientInfo]" 改为单个 vpid，回包在 RemoteConfig
//      之前追加解析好的 ClientInfo。
//   3：注册回包里的隐藏名单升级成完整的框架配置（LibrarySets 四份表）。
//   4：ClientInfo 精简（去掉与 vuid 恒等的 uid、以及可推导的 baseVUid，新增
//      parentVpid），注册请求增加「报的是自己的还是父进程的 vpid」标志。
#define BOX_LINK_PROTOCOL_VERSION 4

// 「没有父进程」的 parentVpid：由宿主 stub 直接拉起的虚拟应用主进程一律是它。
#define BOX_LINK_ROOT_PARENT_VPID (-1)

// 事务码。方向由「谁发起」决定，同一个码在两个方向上含义一致。
typedef enum box_link_sock_code {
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
    BOX_LINK_SOCK_REGISTER = 1,
    // 回复消息专用（socket 内部使用），业务不直接发。
    BOX_LINK_SOCK_REPLY = 0,
    // 双向。in: i32 functionId, byte[] payload  out: i32 status, byte[] reply
    BOX_LINK_SOCK_INVOKE = 4,
    // 服务端 → 客户端。in: (空)  out: i32 result
    BOX_LINK_SOCK_QUIT = 5,
    // 服务端 → 客户端。in: string[] libraries  out: i32 result, i32 appliedCount
    BOX_LINK_SOCK_SET_HIDDEN_LIBRARIES = 6,
    // 服务端 → 客户端。in: RemoteConfig  out: i32 result
    BOX_LINK_SOCK_SET_CLIENT_CONFIG = 7,
    // 双向。in: (空)  out: (空)。附带 SCM_RIGHTS 传一个共享内存 fd：发送方把自己
    // 要写的区域交给对方只读映射。
    BOX_LINK_SOCK_ATTACH_REGION = 8,
    // 服务端 → 客户端。in: LibrarySets  out: i32 result, i32 appliedCount
    // 与 BOX_LINK_SOCK_SET_HIDDEN_LIBRARIES 的区别：那条只换「隐藏」一份表，本条换
    // 整份配置。
    BOX_LINK_SOCK_SET_LIBRARY_SETS = 9,
} box_link_sock_code_t;

// 负数一律是错误，非负按各自语义解释。
typedef enum box_link_result_code {
    BOX_LINK_OK = 0,
    BOX_LINK_ERR_UNAVAILABLE = -1,
    BOX_LINK_ERR_BAD_ARGUMENT = -2,
    BOX_LINK_ERR_TOO_LARGE = -3,
    BOX_LINK_ERR_REMOTE = -4,
    BOX_LINK_ERR_PERMISSION = -5,
    BOX_LINK_ERR_VERSION = -6,
} box_link_result_code_t;

// 线格式的硬上限。跨进程缓冲区，必须先本地卡住长度再接。
#define BOX_LINK_MAX_PROCESS_NAME 128
#define BOX_LINK_MAX_PACKAGE_NAME 256
#define BOX_LINK_MAX_PREFIX 512

// LibrarySets 线上格式的 presence 位：置位的桶才带一份 string[]，未置位表示
// 「这一桶不下发、对端保持当前值」。
#define BOX_LINK_LIBRARY_SET_HIDDEN (1 << 0)
#define BOX_LINK_LIBRARY_SET_SELF (1 << 1)
#define BOX_LINK_LIBRARY_SET_SHIM (1 << 2)
#define BOX_LINK_LIBRARY_SET_DIRECTORIES (1 << 3)

#define BOX_LINK_MAX_HIDDEN_LIBRARIES 64
#define BOX_LINK_MAX_OWNED_DIRECTORIES 16
#define BOX_LINK_MAX_DIRECTORY_LENGTH 512
#define BOX_LINK_MAX_LIBRARY_NAME 128
#define BOX_LINK_MAX_WIRE_STRING 1024
#define BOX_LINK_MAX_REGISTERED_CLIENTS 512

// 单次函数调用的载荷上限。
#define BOX_LINK_MAX_PAYLOAD (64 * 1024)

// 消息体超过这个长度就走共享内存（数据面），否则内联在 socket 消息里。内联永远
// 可用：共享内存建不起来时只是退回全内联，不会失败。
#define BOX_LINK_INLINE_LIMIT 1024

// 进程身份。字段顺序即线格式顺序，读写必须严格对称。
typedef struct box_link_client_info {
    int32_t pid;
    int32_t vpid;
    // 虚拟应用主进程没有父进程，这里必须是 BOX_LINK_ROOT_PARENT_VPID。
    int32_t parent_vpid;
    int32_t vuid;
    int32_t user_id;
    char package_name[BOX_LINK_MAX_PACKAGE_NAME];
    char process_name[BOX_LINK_MAX_PROCESS_NAME];
} box_link_client_info_t;

// 服务端下发到子进程的运行时配置。ClientInfo 是"我是谁"，RemoteConfig 是"你该按
// 什么参数工作"（io 重定向根、宿主包名等）。
typedef struct box_link_remote_config {
    int32_t user_id;
    int32_t vpid;
    char package_name[BOX_LINK_MAX_PACKAGE_NAME];
    char internal_prefix[BOX_LINK_MAX_PREFIX];
    char external_prefix[BOX_LINK_MAX_PREFIX];
    char host_package[BOX_LINK_MAX_PACKAGE_NAME];
} box_link_remote_config_t;

// 有长度上限的字符串拷贝。源不是 C 字符串（例如从环境变量里切出来的字段，后面紧接
// 下一个字段）时用 _span 版。
void box_link_copy_truncated_span(char *destination, size_t size, const char *source,
                                 size_t source_length);
void box_link_copy_truncated(char *destination, size_t size, const char *source);

// 零值初始化（C 没有默认成员初值）。
void box_link_client_info_init(box_link_client_info_t *info);
void box_link_remote_config_init(box_link_remote_config_t *config);

// ------------------------------------------------------------------
// socket 传输层的字节流编解码（纯 header，两端各编译一份）
// ------------------------------------------------------------------
//
// 不能用 Parcel：它的布局平台私有还带 binder 对象，marshal 不成字节流。这里只做
// 最朴素的小端定长 / 长度前缀编码，字段顺序与上面的结构体一一对应。

typedef struct box_wire_writer {
    box_buf_t buffer;
} box_wire_writer_t;

void box_wire_writer_init(box_wire_writer_t *writer);
void box_wire_writer_free(box_wire_writer_t *writer);

void box_wire_write_i32(box_wire_writer_t *writer, int32_t value);
// NULL 写成 -1，读侧还原成空串。
void box_wire_write_string(box_wire_writer_t *writer, const char *value);
void box_wire_write_string_span(box_wire_writer_t *writer, const char *value, size_t length);
void box_wire_write_strings(box_wire_writer_t *writer, const box_name_list_t *values);
void box_wire_write_bytes(box_wire_writer_t *writer, const uint8_t *data, size_t size);
void box_wire_write_buf(box_wire_writer_t *writer, const box_buf_t *value);
void box_wire_write_client_info(box_wire_writer_t *writer, const box_link_client_info_t *info);
void box_wire_write_remote_config(box_wire_writer_t *writer,
                                  const box_link_remote_config_t *config);

// 先写 presence 掩码，只写带标志的表：没有标志 = 这一桶保持调用方当前值，有标志
// 且为空 = 显式清空。两者必须能区分，否则一次「只下发隐藏名单」会把对端的自身库表
// / shim 表清空，PLT 腿随即开始给自己打补丁。
void box_wire_write_library_sets(box_wire_writer_t *writer,
                                 const box_config_library_sets_t *sets);

// SOCK_SEQPACKET 自带消息边界，不需要总长度字段。
void box_wire_write_code(box_wire_writer_t *writer, uint32_t value);

box_buf_t *box_wire_writer_data(box_wire_writer_t *writer);

// 解析失败后 ok 变 false，后续调用立即返回 false —— 调用方只在最后检查一次。
typedef struct box_wire_reader {
    const uint8_t *data;
    size_t size;
    size_t position;
    bool ok;
} box_wire_reader_t;

void box_wire_reader_init(box_wire_reader_t *reader, const uint8_t *data, size_t size);
bool box_wire_reader_ok(const box_wire_reader_t *reader);

bool box_wire_read_i32(box_wire_reader_t *reader, int32_t *out);
// 读进定长缓冲（等价于旧的 string_into）：超长截断，不失败。
bool box_wire_read_string_into(box_wire_reader_t *reader, char *out, size_t capacity);
// 读进可增长缓冲（等价于旧的 string(std::string*)）：超长失败。
bool box_wire_read_string(box_wire_reader_t *reader, box_buf_t *out, size_t capacity);
bool box_wire_read_strings(box_wire_reader_t *reader, box_name_list_t *out, size_t max_count,
                           size_t max_length);
bool box_wire_read_bytes(box_wire_reader_t *reader, box_buf_t *out, size_t max_size);
bool box_wire_read_client_info(box_wire_reader_t *reader, box_link_client_info_t *info);
bool box_wire_read_remote_config(box_wire_reader_t *reader, box_link_remote_config_t *config);
// 与 box_wire_write_library_sets 严格对称。任一表超限立即失败（不截断）。
bool box_wire_read_library_sets(box_wire_reader_t *reader, box_config_library_sets_t *sets);
bool box_wire_read_code(box_wire_reader_t *reader, uint32_t *out);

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
// fd 通过 SCM_RIGHTS 随 BOX_LINK_SOCK_ATTACH_REGION 传出（unix socket 支持传 fd，
// binder 不支持 —— 这也是数据面必须挂在 socket 上的原因）。

// 必须是 2 的幂。两端编译自同一份头文件所以不需要协商；改这个值必须同时抬
// BOX_LINK_PROTOCOL_VERSION。
#define BOX_LINK_REGION_CAPACITY (256 * 1024)
// 头部单独占一页，数据区紧跟其后，方便两端用同一套偏移计算。
#define BOX_LINK_REGION_HEADER_SIZE 4096
#define BOX_LINK_REGION_SIZE (BOX_LINK_REGION_HEADER_SIZE + BOX_LINK_REGION_CAPACITY)
// 单条记录上限（长度前缀占 4 字节）。
#define BOX_LINK_REGION_MAX_RECORD (BOX_LINK_REGION_CAPACITY - 4)

// 不透明类型：布局只在 link_shm.c 里。
typedef struct box_link_shm_region box_link_shm_region_t;

// 创建本端发送区（可写）。NULL 表示当前环境不支持共享内存。
box_link_shm_region_t *box_link_shm_create(void);

// 映射对端交给我们的发送区。成功时接管 fd 并立刻关闭它（映射自己持有引用），失败
// 时不碰 fd，由调用方 close —— 两边都关会对同一编号关两次。
box_link_shm_region_t *box_link_shm_attach(int fd);

void box_link_shm_destroy(box_link_shm_region_t *region);

// 只有 create() 出来的区域有 fd，用于 SCM_RIGHTS 传递。
int box_link_shm_fd_of(box_link_shm_region_t *region);

// 生产者：写一条记录。空间不足返回 false（调用方应退回内联）。
bool box_link_shm_write_record(box_link_shm_region_t *region, const uint8_t *data,
                               size_t size);

// 消费者：取一条记录（先进先出）。
bool box_link_shm_read_record(box_link_shm_region_t *region, box_buf_t *out);

// ------------------------------------------------------------------
// 传输层：AF_UNIX / SOCK_SEQPACKET 抽象命名空间
// ------------------------------------------------------------------
//
// 为什么不用 binder / socketpair：libvmpreload.so 会被 LD_PRELOAD 进访客进程及其
// 所有子孙进程，其中大量进程（ProcessBuilder 起的 ls/sh/toybox）根本没有 ART，也不
// 走任何 Java 代码，需要 ART 引路的通道覆盖不到它们；纯 native 进程也拿不到第一个
// AIBinder（见文件头）。所以：
//   * 地址只由 getuid() 推导，抽象命名空间不落文件系统、不需要环境变量，同 uid 的
//     进程天然能找对地方；
//   * 服务端用 SO_PEERCRED 拿内核给出的 pid/uid，再问宿主注册的解析器（或沿
//     /proc/<pid>/stat 的 ppid 往上找已注册的祖先），把 native 子进程挂到正确的
//     ClientInfo / RemoteConfig 下（ls 因此也能拿到正确的目录前缀）；
//   * 消息是长度自描述的小端字节流，双向 request/reply，支持服务端主动下发
//     （自杀 / 名单 / 配置）与反向函数调用，可附带一个 fd（SCM_RIGHTS）。

// 回复消息专用的事务码：回复统一用它 + requestId 关联，这样同一条连接上可以并发收发。
#define BOX_LINK_SOCK_REPLY_CODE 0

// 一条消息的处理回调。body 是去掉 (code, requestId) 之后的负载；返回 true 时若
// reply 非空则为回包内容。peer_pid 是本条连接的对端 pid（内核可信）。
//
// fd 是随消息经 SCM_RIGHTS 传过来的描述符（共享内存数据面用），没有则为 -1。
// 收到 fd 时所有权归回调：要么自己 close，要么交给 box_link_shm_attach（它映射完
// 就会 close）。回调返回 false 时由本层负责关闭它。
typedef bool (*box_link_dispatch_t)(int32_t peer_pid, uint32_t code, const uint8_t *body,
                                   size_t size, int fd, box_buf_t *reply);

// 对端断开时回调（服务端用它清理注册表）。可为 NULL。
typedef void (*box_link_peer_gone_t)(int32_t peer_pid);

// 注册成功后的回调：service 按 vpid 下发的完整身份 + 运行期配置 + 框架自有 native
// 制品名单。本进程从 preload 起就要按它过滤 /proc/self/maps，所以由实现方应用，
// socket 层不关心这些模块的存在。在后台线程里执行，实现必须无锁、不做阻塞调用。
// 可为 NULL。
typedef void (*box_link_registered_t)(const box_link_client_info_t *info,
                                     const box_link_remote_config_t *config,
                                     const box_config_library_sets_t *library_sets);

// 启动后台连接线程，立即返回。连不上就按退避重试，直到进程消失。返回 false 只表示
// 线程没起来。重复调用是幂等的。
//
// seed 里只需要 vpid（pid 由实现补齐），身份与配置全部由 service 按 vpid 下发。
// report_as_child 决定 seed->vpid 的语义：
//   * false —— 本进程自己的 vpid，service 按它查 ProcessRecord；
//   * true  —— 父进程的 vpid，service 会新分配一个并登记子孙记录，分配结果放在回包
//     里。注册成功后标志自动落回 false。
bool box_link_client_start(const box_link_client_info_t *seed, bool report_as_child,
                          box_link_dispatch_t dispatch, box_link_registered_t on_registered);

// 阻塞等待首次 clientconfig 下发（on_registered 已执行完毕）。返回 false 表示超时或
// 对端拒绝，调用方应降级继续（不能让进程永久卡住）。
bool box_link_client_wait_for_first_config(int timeout_ms);

bool box_link_client_connected(void);

// 同步请求。reply 可为 NULL；body 可为 NULL（size 必须为 0）。失败 / 超时返回 false。
bool box_link_client_request(uint32_t code, const uint8_t *body, size_t body_size,
                            box_buf_t *reply, int timeout_ms);

// 随消息把一个 fd 交给对端（SCM_RIGHTS）。成功后 fd 仍归调用方，需要自己 close。
// 用于共享内存数据面上报自己的发送区。
bool box_link_client_send_fd(uint32_t code, const uint8_t *body, size_t body_size, int fd,
                            box_buf_t *reply, int timeout_ms);

// 在抽象命名空间 \0blackbox.link.<uid> 上监听。幂等。dispatch 为空或监听失败返回 false。
bool box_link_server_start(uint32_t uid, box_link_dispatch_t dispatch);
void box_link_server_stop(void);
void box_link_server_set_peer_gone(box_link_peer_gone_t callback);
bool box_link_server_has_peer(int32_t pid);

// 向一个已注册的连接发起同步请求。对端不存在 / 超时返回 false。
bool box_link_server_request(int32_t pid, uint32_t code, const uint8_t *body, size_t body_size,
                            box_buf_t *reply, int timeout_ms);

// 同上，但随消息附带一个 fd（SCM_RIGHTS）。fd 仍归调用方。
bool box_link_server_send_fd(int32_t pid, uint32_t code, const uint8_t *body, size_t body_size,
                            int fd, box_buf_t *reply, int timeout_ms);

// ------------------------------------------------------------------
// 通用「互相调用对方 native 函数」的函数表
// ------------------------------------------------------------------
//
// 两端各有一份（进程私有）：子进程注册自己的函数，服务进程通过 link 通道用
// functionId 调用，反之亦然。函数表本身不跨进程共享 —— 跨进程只传 functionId 与
// 一段不透明字节，语义由两侧注册的 handler 约定（同一份 .so 的两个实例，序列化
// 格式留给业务自己定比固定一套 Parcel 语义更灵活）。

// handler 在对端的 socket 读线程上同步执行，必须满足：可重入（同一函数可能被并发
// 调用）、不阻塞（占住读线程会让整条连接上的请求超时）、不抛异常（跨不了 C ABI）。
// 返回 false 表示执行失败，reply 内容被丢弃。
typedef bool (*box_link_handler_t)(const uint8_t *data, size_t size, box_buf_t *reply);

// 重复注册同一个 functionId 会覆盖旧 handler，返回 true 表示是覆盖。
bool box_link_register_handler(int32_t function_id, box_link_handler_t handler);

// 分发。找不到 handler 返回 false；handler 返回 false 时 reply 被清空。
bool box_link_dispatch_handler(int32_t function_id, const uint8_t *data, size_t size,
                              box_buf_t *reply);

// ------------------------------------------------------------------
// 访客进程端点（libvmpreload.so）
// ------------------------------------------------------------------
//
// 生命周期：preload 构造函数里（Java 可能根本不存在）就启动连接线程，凭 BOX_VPID
// 向宿主 :black 进程注册；link 是 preload 的首位模块，会阻塞到 service 按 vpid
// 下发 clientconfig 为止，之后才继续 hide/io/syscall。这里没有任何 JNI、没有 Java
// 参与的路径 —— 那正是本模块存在的理由。

// preload 模块入口：读 BOX_VPID，注册并阻塞等待 clientconfig。
void box_link_preload_init(void);

// 告诉本进程自己的 vpid，并按需同步注册 + 等待 clientconfig。给 ART 进程用：zygote
// fork 出来的进程没有 BOX_VPID，Java 侧拿到 ClientConfig 后调
// VMCore.native_setVpid(vpid) 补上。返回 false 表示注册失败或等配置超时。
bool box_link_set_vpid(int32_t vpid, bool wait_for_config);

// 主动调用服务端注册的函数（配合 box_link_register_handler）。reply 可为 NULL。
bool box_link_client_invoke_service(int32_t function_id, const uint8_t *data, size_t size,
                                   box_buf_t *reply);

// ------------------------------------------------------------------
// 运行期可下发的框架自有 native 制品名单
// ------------------------------------------------------------------
//
// hide 模块在 preload 阶段已经装好 /proc/self/maps 行过滤与 dl_iterate_phdr 过滤，
// 这里把服务进程下发的名单发布进 Config 并把两个挂点接上 —— 于是不必重编、也不必
// 重启访客进程就能隐藏新库。名单只有一个存放点（Config 的不可变快照）。
//
// 覆盖式设置隐藏名单（不是追加，避免历次下发累积成不可回收的集合），其余三份表保持
// 当前值。返回实际生效的条目数；0 表示 hide 模块没装上行过滤器（名单仍被记录下来
// 供诊断）。
size_t box_link_set_hidden_libraries(const box_name_list_t *libraries);

// 覆盖式设置整份框架配置（四份表一起，注册回包与 BOX_LINK_SOCK_SET_LIBRARY_SETS 用）。
// 返回值语义同上（隐藏条目数）。
size_t box_link_set_library_sets(const box_config_library_sets_t *sets);

#ifdef __cplusplus
}
#endif

#endif  // BOX_LINK_LINK_H
