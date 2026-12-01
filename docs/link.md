# BlackBox Native Link 服务 (link service)

本文档描述 BlackBox 的 native 进程互联系统：访客进程（含它们 fork / exec 出来的子孙进程）如何向宿主 `:black` 进程注册自己，以及宿主如何向它们下发自杀、隐藏 so 列表、运行时配置，双方如何互相调用对方的 native 函数。

**目录**

- [概述](#概述) · [为什么不是 binder](#设计取舍为什么不是-binder) · [整体架构](#整体架构) · [模块划分](#模块划分)
- [传输层](#传输层)（地址与连接 / 消息帧 / 线程模型 / 死锁规避）
- [协议](#协议)（事务码 / 结果码 / 数据结构）
- [身份解析](#身份解析) · [数据面：共享内存](#数据面共享内存)
- [生命周期](#生命周期)（客户端启动 / 连接循环 / fork / exec / 服务端启动 / 断开）
- [下发能力](#下发能力)（自杀 / 隐藏 so / 配置 / 互调函数）
- [Java 层 API](#java-层-api) · [app 侧界面](#app-侧已注册进程界面)
- [排查](#排查) · [已知限制](#已知限制) · [相关文件](#相关文件)

## 概述

link 是一套**纯 native、零 Java 依赖**的进程互联通道。它解决的核心问题是：

> 被 `libvmpreload.so` 注入的进程，未必有 ART。

`libvmpreload.so` 会被加载进虚拟应用以及它的**所有子孙进程**。虚拟应用用 `ProcessBuilder` 起一个 `ls -la /`，那个 `ls` 进程里既没有 `JavaVM`，也没有走任何 Java 代码的能力。任何以 Java 为引路的通道（`VMCore` 的 JNI 方法、`IBinder`、`ContentProvider`）在它面前都是死路。而正是这类进程最需要知道"我该按哪个虚拟根目录工作"。

因此 link 的传输层是一条 AF_UNIX 通道：

| 平面 | 内容 | 实现 |
| --- | --- | --- |
| 控制面 | 注册、身份、配置、隐藏 so 列表、自杀、函数调用 | AF_UNIX `SOCK_SEQPACKET`，抽象命名空间 |
| 数据面 | 大载荷函数调用的参数与返回值 | 匿名共享内存的 SPSC 环形缓冲，fd 经 `SCM_RIGHTS` 传递 |

一条链路上同时具备三种能力：

1. **子进程 → 服务进程**：注册自己，拿回运行期配置（`ClientConfig` 的等价物）与隐藏 so 名单；反向调用服务进程注册的函数。
2. **服务进程 → 子进程**：随时下发自杀请求、替换隐藏 so 名单、热更新配置；调用子进程注册的函数。
3. **只带一个整数**：地址只由 `getuid()` 推导。被 exec 的进程环境里只有 `BOX_VPID`（**父进程**的 vpid）；目录前缀 / user id / 宿主包名 / 身份全部由 service 按 vpid 下发（clientconfig）。

## 设计取舍：为什么不是 binder

最初的实现用的是 binder（`libbinder_ndk` 运行期 dlopen + 通过 Java 侧的 `Binder` 引导）。它在真机上工作过，但**无法覆盖全部目标进程**，最终被整体删除。原因有四条，全部是硬约束：

1. **native 当服务端必须先有一个 `AIBinder*`**，而拿到它的途径只有两条：
   - `AIBinder_fromJavaBinder(env, javaBinder)` —— 需要 ART 与一个 Java 对象。纯 native 进程没有。
   - 向 servicemanager 注册 —— 需要 `servicemanager:service_manager add` 权限，应用域（untrusted_app）没有。
2. **binder 句柄不能经 `SCM_RIGHTS` 传递**。它由内核在 binder 事务里翻译，不是一个普通的文件描述符，无法随 unix socket 传给另一个进程。
3. **fork 继承的 `/dev/binder` 不可复用**：`binder_proc` 是 per-open 的，子进程继续用父进程的映射只会得到 `DEAD_OBJECT` 或权限错误。
4. **NDK sysroot 的 `libbinder_ndk.so` 只存在于 API 29+ 层**（23 / 28 层没有），且没有 `ABinderProcess_*` 系列（native 侧服务端 API）。

结论：`ProcessBuilder` 起的 `ls` / `sh` / `toybox` 永远拿不到第一个 binder。而 link 存在的理由恰恰是覆盖它们。所以控制面统一走 socket —— 这也是"binder 句柄不能传递"反过来变成优势的地方：**socket 可以传 fd**，于是数据面能挂共享内存。

需要区分的是：**Android binder 在 link 里仍然被使用，但只用在 Java 层**。app 主进程（另一个 APK）通过 `BindProvider` + `ILinkManager` AIDL 查注册表、发自杀 —— 那条路两端都有 ART，binder 工作得很好。link 自己（native ↔ native）完全不用 binder。

## 整体架构

```mermaid
graph TD
    subgraph guest["访客进程（vapp，有 ART）"]
        A1[libvmpreload.so 构造函数] --> A2[preload::run]
        A2 --> A3["link 模块 priority=0<br/>preload_init()（阻塞等 clientconfig）"]
        A3 --> A4[建 outbox 共享内存]
        A3 --> A5[client_loop 后台线程]
    end

    subgraph child["子孙进程（ls / sh / fork 子进程，无 ART）"]
        C1[exec 后重新跑构造函数] --> C2[同样调 preload_init]
        C2 --> C3[client_loop]
    end

    subgraph host[":black 服务进程"]
        S1["LinkEncapsulation.init()<br/>Java"]
        S1 --> S2["libbmlink.so<br/>service_socket_start"]
        S2 --> S3[accept_loop]
        S3 --> S4[每连接一个 read_loop]
        S4 --> S5[dispatch → 注册表]
        S1 --> S6["installResolvers<br/>resolveClient / resolveConfig"]
        S6 -.JNI 回调.-> S5
        S7["BLinkManagerService<br/>ILinkManager.aidl"] --> S1
    end

    A5 -->|"connect 抽象地址 .blackbox.link.uid"| S3
    C3 -->|connect| S3
    S5 -->|"注册回包：RemoteConfig + 框架名单"| A4
    S5 -->|"kSockQuit / kSockSetHiddenLibraries / kSockSetLibrarySets / kSockSetClientConfig / kSockInvoke"| A4
    A4 -->|"kSockInvoke（反向）"| S5
```

同一个进程里，`libvmpreload.so` 提供**客户端**（`Bcore/box-native/src/main/jni/link/` 的 `link_client` 一侧），`libbmlink.so` 提供**服务端**（`Bcore/src/main/jni/link/` 的 `link_service` 一侧）。服务进程自己也是普通应用进程，两个库**可能同时出现在它里面** —— 它们编了同一份 `link_registry.cpp` / `link_socket.cpp` / `link_shm.cpp`（两端共用的源码仍在 box-native），C++ 符号完全同名。一旦同时存在，动态链接器的全局符号解析会让一边的 `register_handler` 落到另一边的函数表上："注册在 A、派发在 B"，表现为函数找不到。

所以：

- `libbmlink.so` 用 `-Wl,-Bsymbolic` 链接，让本库内部引用绑定到自己的定义（`Bcore/src/main/jni/CMakeLists.txt:69`）；
- `link/link.h` 里的事务码、上限、`ClientInfo` / `RemoteConfig` 全部是 `constexpr` / POD（`class box::Link` 的静态成员），没有可变全局符号可以串。

## 模块划分

按工作范围分两个目录，不混在一起：service 侧只放在宿主模块，其余（两端共用 + 访客侧）放在 box-native。

**`Bcore/box-native/src/main/jni/link/`（共 6 个文件，1 个头 + 5 个 `.cpp`）**：

> **重构后只有 `link/link.h` 一个头**：旧的 `link_protocol.h` / `link_wire.h` / `link_shm.h` /
> `link_socket.h` / `link_registry.h` / `link_hidden.h` / `link_client.h` **已全部并入 `link.h`**，
> 不要再引用它们。头里是单一 `class box::Link` 的静态成员 + 嵌套类
> `Link::Wire`（含 `Link::Wire::Writer` / `Link::Wire::Reader`）、`Link::Shm`、`Link::Sock`。

| 文件 | 职责 | 编进 |
| --- | --- | --- |
| `link.h` | 事务码 / 结果码 / `ClientInfo` / `RemoteConfig` / 各类上限 / 字节流编解码（`Link::Wire`）/ 共享内存（`Link::Shm`）/ 传输层（`Link::Sock`）/ 函数表（`Link::Handler`）—— 全部在 `class box::Link` 里 | 两个 so |
| `link_socket.cpp` | AF_UNIX 传输层：连接、消息帧、同步请求、fork 处理 | 两个 so |
| `link_shm.cpp` | 共享内存数据面（SPSC 环形缓冲） | 两个 so |
| `link_registry.cpp` | `functionId → handler` 函数表（两端各一份） | 两个 so |
| `link_hidden.cpp` | 运行期下发的框架名单（发布进 `box::Config`，并接管 hide 模块挂点） | 只编进 `libvmpreload.so` |
| `link_client.cpp` | 客户端端点：`Link::preload_init()` / `Link::client_invoke_service()` | 只编进 `libvmpreload.so` |

**`Bcore/src/main/jni/link/`（共 4 个文件，service 侧专属）**：

| 文件 | 职责 | 编进 |
| --- | --- | --- |
| `link_ancestry.h/.cpp` | `class box::Ancestry`：沿 `/proc/<pid>/stat` 的 ppid 链找祖先（只被 `LinkService` 用） | 只编进 `libbmlink.so` |
| `link_service.h/.cpp` | `class box::LinkService`：服务端端点（注册表、下发、反向调用），**全部 static 成员** | 只编进 `libbmlink.so` |

> 旧 `namespace box::link` 与 `namespace box::Link::ancestry` **已不存在**（内层命名空间全部类化）。

链接关系：

- `Bcore/box-native/src/main/jni/CMakeLists.txt` 的 `BOX_LINK_SOURCES` = `link_registry / link_hidden / link_client / link_socket / link_shm`，编进 `libvmpreload.so`。**不含 service 侧源码**：访客进程不需要注册表与祖先归属，也不该把它们打进 shim。
- `Bcore/src/main/jni/CMakeLists.txt` 的 `bmlink` = `bmlink.cpp` + 本地 `link/link_service.cpp` / `link/link_ancestry.cpp` + 从 box-native 取的 `link_registry / link_socket / link_shm`，`target_link_options(bmlink PRIVATE -Wl,-Bsymbolic)`。用 `-Bsymbolic` 是为了消除与 `libvmpreload.so` 同名符号的串味。
- `bmlink` 的 `target_include_directories` 现在只挂**两个根**：本模块 `jni/`（解析 `"link/link_service.h"`）与 `box-native/.../jni/`（解析 `"link/link.h"` / `"config/config.h"` / `"log.h"`）。**第三个根 `${BOX_NATIVE_JNI_DIR}/link` 已被移除** —— 共用头只剩 `link/link.h` 一份，按带目录名的形式引用即可。

## 传输层

### 地址与连接

服务端在**抽象命名空间**上监听：

```
\0blackbox.link.<uid>
```

- `sun_path[0] == '\0'`，其后是名字本体（不含结尾 0），见 `link/link_socket.cpp:116` 的 `make_address`。
- 名字只由 `getuid()` 拼出来。同一个 uid 下所有进程（宿主、虚拟应用、它们 exec 的 `ls`）天然指向同一个地址，**不需要任何环境变量、不落文件系统、不需要清理残留文件**。
- 抽象命名空间不会留下 inode，进程退出即消失，所以不存在"上次的 socket 文件还在但没人听"的问题。

连接建立时服务端用 `SO_PEERCRED` 取内核给出的 pid / uid，并校验 `peer_uid == 本进程 uid`，不同则立刻 `close` 并 `LOGW("link-sock: rejected a connection from uid %d")`。**这个 pid 是内核可信的**，是后续一切身份解析的起点 —— 客户端可以谎报自己的包名，但不能谎报自己的 pid。

所有 fd 都带 `SOCK_CLOEXEC` / `accept4(..., SOCK_CLOEXEC)`：exec 出来的子孙进程绝不能继承这条连接，否则服务端会一直认为原进程还活着。

### 消息帧格式

`SOCK_SEQPACKET` 保留消息边界，一跳一条消息。每条消息：

| 偏移 | 长度 | 内容 |
| --- | --- | --- |
| 0 | 4 | `code`（`SockCode`，小端 uint32） |
| 4 | 4 | `requestId`（小端 int32，由发起方分配） |
| 8 | n | body（长度 = 消息总长 - 8） |

`kHeaderSize = 8`，`kMaxMessage = kMaxPayload + 4096`。收消息时用 `MSG_TRUNC` 检测超长：真超了就整条丢弃并 `LOGW("link-sock: dropped a truncated message (%zd bytes) from pid %d")`，绝不半截解析。

回复消息统一用 `kReplyCode = 0` + 原 `requestId` 关联。这样**同一条连接上可以并发收发**：既能处理对端发来的请求，也能发出自己的请求。

body 的编码在 `Link::Wire`（`link/link.h`）里：全部小端，整数定长，字符串/字节数组带 `int32` 长度前缀（`nullptr` 字符串写成 `-1`，读侧还原成空串）。`Reader` 一旦越界就把 `ok_` 置 false，后续所有调用立即返回 false —— 调用方只需要在最后检查一次。所有长度的上限（`kMaxWireString` / `kMaxPayload` / `kMaxHiddenLibraries` ...）都在读到长度的那一刻先卡住，避免对端用一个巨大长度值让我们预分配。

### 线程模型

```
客户端进程                             服务端进程
┌─────────────────────┐               ┌──────────────────────┐
│ client_loop 线程    │──connect─────▶│ accept_loop 线程     │
│  · 连不上就退避重连 │               │  · 每连接起一个      │
│  · 注册、等配置     │◀─注册回包─────│    read_loop（detach）│
│                     │               │                      │
│ read_loop（detach） │◀─下发/调用────│ 业务线程（Java 侧）  │
│  · 完成 Pending     │──回复────────▶│  · server_request    │
└─────────────────────┘               └──────────────────────┘
```

要点：

- **每条连接一个 detached 读线程**，它独占 fd 的读方向：收消息 → 若是 `kReplyCode` 就完成对应的 `Pending`，否则调 `dispatch` 拿到回包再写出去。
- **写方向由 `conn->write_mutex` 串行化**，`send(..., MSG_NOSIGNAL)` 避免对端已死时收到 `SIGPIPE`。
- **同步请求** = 在连接上挂一个栈上的 `Pending`（含 `requestId`）→ 写请求 → `cv.wait_for(deadline)`。读线程收到匹配 `requestId` 的回复时填结果并 `notify_all`。超时 `LOGW("link-sock: request %u to pid %d timed out")` 并返回 false。
- 默认超时 **800ms**。自杀请求用 **200ms**（对端收到后立刻安排 `SIGKILL`，回包可能是它能写出的最后一条消息，长等没有意义）；交共享内存 fd 用 **300ms**。
- `Connection` 是**引用计数**的（`std::atomic<int32_t> refs`，`retain_connection` / `release_connection`），不是 `unique_ptr`。原因：读线程持有裸指针，容器 `reset()` 会在读线程正停在 `poll(conn->fd)` 上时把对象删掉 —— 那是 UAF。关闭统一走 `close_connection()`（幂等），由最后一个持有者释放。

### 死锁规避

这套代码里最容易犯的错误都是"持锁做同步请求"。铁律：

1. **`start_reader(conn)` 必须排在 `client_register` 之前**。注册是一次同步请求，它的回包必须由读线程交给 `Pending`；读线程还没起来就必然等满 800ms 超时，然后重连、再超时 —— 无限循环。真机上表现为每 800ms 刷一条 `link-sock: request 1 to pid X timed out`。
2. **`handle_register` 跑在对端的读线程上**，所以它只能写回包，**绝不能在这条连接上再发同步请求**（下发的配置与隐藏名单因此刻意塞进注册回包一起返回）。
3. **`service_set_remote_config` 必须分三段取锁**：锁内抓快照 → 锁外 `config_for`（它会再取同一把锁，还会回调 Java，而 `BProcessManager` 里还有它自己的锁）→ 锁内写回 → 锁外逐个推送。持锁调 `config_for` 必然自锁。
4. **`hand_outbox_to` 必须在注册表锁外**：那是一次同步请求，对端要 `mmap` 完才回包，持锁跑它会把整张注册表堵住。
5. **`dispatch_handler` 在锁外调用**，handler 由业务代码提供，不该被我们的锁限制。
6. **父进程的锁在 fork 之后可能永远解不开**（持锁的线程在子进程里不存在），所以客户端状态在 fork 之后**绝不去 lock 旧状态的互斥锁**。

## 协议

### 事务码

方向由"谁发起"决定，同一个码在两个方向上含义一致。

| 码 | 值 | 方向 | in | out |
| --- | --- | --- | --- | --- |
| `kSockRegister` | 1 | 客户端 → 服务端 | `i32 version, i32 vpid, i32 isChild` | `i32 result, ClientInfo, i32 hasSets, RemoteConfig, [LibrarySets]` |
| `kSockInvoke` | 4 | 双向 | `i32 functionId, i32 useRegion, [i32 length \| byte[] payload]` | `i32 status, i32 replyRegion, [i32 length \| byte[] reply]` |
| `kSockQuit` | 5 | 服务端 → 客户端 | 空 | `i32 result` |
| `kSockSetHiddenLibraries` | 6 | 服务端 → 客户端 | `string[] libraries` | `i32 result, i32 appliedCount` |
| `kSockSetLibrarySets` | 9 | 服务端 → 客户端 | `LibrarySets`（presence 掩码 + 各桶 `string[]`） | `i32 result, i32 appliedCount` |
| `kSockSetClientConfig` | 7 | 服务端 → 客户端 | `RemoteConfig` | `i32 result` |
| `kSockAttachRegion` | 8 | 双向 | 空（fd 走 `SCM_RIGHTS`） | 空 |
| `kSockReply` | 0 | 内部 | — | — |

编码是 `1, 4, 5, 6, 7, 8, 0` —— **2 和 3 是有意的空洞**。它们曾经是 `kSockUnregister` 与 `kSockPullConfig`，在"注册即隐含 keep alive"的语义下被删除：

- **没有注销**：连接断了就等于注销。服务端的 `on_peer_gone` 会在读线程收到 EOF 时把该 pid 从注册表摘掉并释放它的共享区。
- **没有拉取配置**：配置与隐藏名单总是在注册回包里一次给全，省掉一次往返。

### 结果码

| 码 | 值 | 含义 |
| --- | --- | --- |
| `kOk` | 0 | 成功 |
| `kErrUnavailable` | -1 | 对端不可用 |
| `kErrBadArgument` | -2 | 参数非法 / 线格式解析失败 |
| `kErrTooLarge` | -3 | 超过上限（载荷、注册表容量） |
| `kErrRemote` | -4 | 对端 handler 返回失败 |
| `kErrPermission` | -5 | 服务端认不出这个 pid 属于哪个虚拟应用 |
| `kErrVersion` | -6 | 注册请求的 `version` 与服务端的 `kProtocolVersion` 不一致 |

`kErrPermission` 是唯一有"语义"的错误：它意味着**重试永远不会成功**（除非身份后来被补全）。客户端据此决定是放弃还是放慢重试（见下节）。

`kErrVersion` 由注册握手发出：客户端在 `kSockRegister` 的首字段带上 `kProtocolVersion`，服务端不符就回它（线格式已改为「按 vpid 注册」，两端 .so 可能来自不同构建，握手能挡住解读错位）。`kErrUnavailable` 仍然**没有任何一处发出**，是为将来预留的位置（对端不可用）；结果码是线格式的一部分，留着比删掉再抬 `kProtocolVersion` 便宜。

### 数据结构

```cpp
struct ClientInfo        // "我是谁"
{
    int32_t pid;             // SO_PEERCRED
    int32_t vpid;            // 本进程的 vpid（子进程由 service 现分配）
    int32_t parentVpid;      // 父进程 vpid；kRootParentVpid(-1) = 虚拟应用主进程
    int32_t vuid;
    int32_t userId;
    char packageName[256];
    char processName[128];
};

struct RemoteConfig      // "我该按什么参数工作"
{
    int32_t userId, vpid;
    char packageName[256];
    char internalPrefix[512];   // 虚拟内部根目录
    char externalPrefix[512];   // 外部虚拟根目录
    char hostPackage[256];      // 宿主包名
};
```

注意 `RemoteConfig` **没有** `processName`：配置是"这个虚拟应用该怎么工作"，进程名属于身份。

`ClientInfo` 里**没有** `uid`/`baseVUid`：虚拟进程真身就以宿主 uid 运行，`uid` 与 `vuid` 恒等、
`baseVUid` 等于 `BUserHandle.getAppId(Process.myUid())`，两者都能在客户端直接算出来，
放在线格式里只会让"哪个 uid 才是真的"这件事继续含糊。`parentVpid` 是唯一无法自算的一项
（子进程不知道 service 给它分了哪个号），所以必须由回包下发。

## 身份解析

服务端拿到一个 pid（`SO_PEERCRED`，内核可信）后，按**三级**顺序解析它属于哪个虚拟应用（`link_service.cpp:118` 的 `resolve_client`，文件在 `Bcore/src/main/jni/link/`）：

```mermaid
graph TD
    A["pid（SO_PEERCRED）+ isChild"] --> Z{"isChild?"}
    Z -->|"1"| ZR["ChildResolver<br/>LinkEncapsulation.resolveChild"]
    ZR -->|"分配新 vpid"| OK0[ClientInfo.parentVpid = 上报的 vpid]
    ZR -->|"null"| E0["回 kErrPermission"]
    Z -->|"0"| B{"VpidResolver<br/>LinkEncapsulation.resolveByVpid"}
    B -->|"命中 BProcessManager"| OK1[ClientInfo]
    B -->|"null"| C{"Java 解析器<br/>resolveClient(pid)"}
    C -->|"命中"| OK2["采信，pid 仍以内核为准"]
    C -->|"null"| D{"沿 ppid 链向上找<br/>已注册的祖先"}
    D -->|"找到"| OK3["继承 vuid/userId/packageName<br/>parentVpid = 祖先 vpid<br/>processName 清空"]
    D -->|"找不到"| E["回 kErrPermission"]
```

**子进程路径（isChild=1）。** 客户端读到 `BOX_VPID` 就说明自己是被 exec 出来的：那个值是**父进程**的 vpid。它把 `isChild=1` 与父 vpid 一起上报，service 调 `LinkEncapsulation.resolveChild(parentVpid, pid)` → `BProcessManager.createChildProcess(...)` 从**子孙池**（从 `StubManifest.CHILD_VPID_START = 100` 起递增，不占 0..99 的 stub 槽位）里取一个空闲号、登记一条只进 `pidsSelfLocked` 的子孙记录，再按新 vpid 把完整 clientconfig 回给客户端。子孙记录不进 `processMap` —— 它们与父进程同进程名，进索引会互相覆盖。

**零级（主路径，isChild=0）：按 vpid 解析。** ART 进程由 Java 侧 `VMCore.native_setVpid(vpid)` 告知自己的 vpid，service 用它查 `BProcessManager.findProcessByVpid(vpid)`。

**第一级：Java 解析器。** `LinkEncapsulation.resolveClient(pid)` 走 `BProcessManager.get().findProcessByPid(pid)`，查出 `vuid,userId,packageName,processName` 交给 native。虚拟应用的所有进程都在 `pidsSelfLocked` 里有记录。

**第三级：祖先链继承。** 沿 `/proc/<pid>/stat` 的 ppid 往上找（`Bcore/src/main/jni/link/link_ancestry`，最多 32 层、不含自身），第一个已注册的祖先就是答案。这一级专门服务没有 ART、也不认识环境变量的进程：

- 访客用 `ProcessBuilder` 起的 `ls -la /` → 父进程是那个虚拟应用进程 → 拿到它的 `internalPrefix`，于是 `ls /` 看到的是虚拟根目录。
- fork 出来的子进程 → 父进程是虚拟应用主进程 → 同理。

继承时**必须**把手上的 pid 换成自己的、`processName` 清空：它继承的是"属于哪个虚拟应用"，不是"我就是那个进程"。`processName` 清空是为了让 UI 显示成"继承了身份"而不是冒用父进程的名字。

解析失败返回 `kErrPermission`。客户端拿到它时：

- 身份已知（`seed.processName[0] != '\0'`）→ `LOGI("link-sock: pid %d was rejected with a known identity; giving up")`，停掉后台线程（重试没有意义）。
- 身份未知 → `usleep(2000ms)` 后继续重试（很可能是 preload 阶段 Java 尚未起来，等一会儿身份就能被解析）。

## 数据面：共享内存

控制面消息都很小（几十到几百字节），走 socket 完全够。但函数调用的载荷上限是 **64KB**，走 socket 意味着两次内核拷贝加一次 socket 缓冲区占用。所以大载荷改走共享内存。

规则很简单（`kInlineLimit = 1024`）：

- `size <= 1024` → 内联在 socket 消息体里。
- `size > 1024` 且共享内存可用 → 写进环形缓冲，消息体里只带 `i32 length`。
- 共享内存建不起来 / 写不进去（环满）→ **退回全内联**。功能不受影响，只是少了优化。

### 环形缓冲布局

每端一块 256KB：

```
0x0000  magic       'LNK1' (0x4C4E4B31)
0x0004  version     uint32（kRegionVersion，当前 1）
0x0008  capacity    uint32（必须是 2 的幂）
0x000C  reserved
0x0010  head        uint32（自由递增，不取模）
0x0014  tail        uint32（自由递增）
0x0018  recordCount uint64
0x1000  data[]      ← 数据区起点
```

下标用 `head & (capacity - 1)`。每条记录 = `u32 length` + 数据，可跨环尾分两段拷。

**同步只用 `__atomic_load_n` / `__atomic_store_n` 的 acquire/release，不用锁**。因为这是严格的**单生产者单消费者**（SPSC）环：所有者只写 head、对端只读 head；所有者只读 tail、对端只写 tail。bionic 的 `PTHREAD_PROCESS_SHARED` robust mutex 在低版本上有坑（进程被 `SIGKILL` 时 mutex 的 owner 状态可能残留），能不用就不用。

### fd 的获得与传递

- 创建：`syscall(__NR_memfd_create = 279, name, MFD_CLOEXEC)`。**必须走 syscall** —— libc 的 `memfd_create` 包装是 API 30 才有的，而 minSdk 是 23。
- 退回：`/dev/ashmem`（自定义 `__ASHMEMIOC = 0x77` + `ASHMEM_SET_NAME` / `ASHMEM_SET_SIZE`）。
- 再不行：不建共享内存，全内联。
- 传递：`SCM_RIGHTS`。客户端注册成功后把自己的 outbox fd 交给服务端；服务端第一次需要向某进程发大载荷时把自己的 outbox fd 交给它（懒做，只交一次）。
- **所有权约定**：`shm::attach(fd)` 成功时接管 fd 并立刻 `close`（`mmap` 自己持有引用），失败时**绝不碰 fd**，由调用方 `close`。两边都 `close` 会对同一编号关两次 —— 中间如果有人 `open` 就会误关别人的 fd。这是本项目踩过的真 bug。

`SCM_RIGHTS` 只能传 unix socket，binder 不支持。这也是"数据面必须挂在 socket 上"的技术原因。

## 生命周期

### 客户端启动顺序

`libvmpreload.so` 被加载的那一刻（Java 可能根本不存在）就执行：

```cpp
// Bcore/box-native/src/main/jni/preload.cpp:85
Preload::register_module("link", &Link::preload_init, 0);
```

`priority = 0` 排在 `hide(100) / io(200) / syscall(300)` **之前**：link 是必须组件，它先凭 `BOX_VPID` 向 service 注册并阻塞到 clientconfig 下发为止；io 的路径重定向配置就来自这里，所以 link 必须先落定。提前到 0 是安全的 —— link 下发隐藏名单时只往 hide 的原子槽里写函数指针，hide 无论何时安装 read hook，读到的都是同一份过滤器。

`Link::preload_init()`（`link/link_client.cpp`）的步骤：

1. 读 `BOX_VPID`（唯一的引导变量）；没有它就不是被 exec 注入的虚拟进程，只回填状态、不注册。
2. 组装 `seed`：`pid = getpid()`、`vpid = BOX_VPID`、`parentVpid = BOX_VPID`（读到的永远是父进程的号），并以 `report_as_child = true` 注册 —— service 会分配一个新 vpid 回填。
3. 锁内 `info = seed`，`outbox == nullptr` 时 `shm::create()`。
4. `sock::client_start(seed, &dispatch, &on_registered)` —— 起后台线程，失败只 `LOGW`（link 不可用不影响进程正常运行）。

### 客户端连接循环

`client_loop`：

- 连不上就退避重连：**200ms → ×2 → 上限 5000ms**。
- 连上之后：**先 `start_reader(conn)`，再 `client_register`**（顺序见"死锁规避"）。
- 注册成功 → 调 `on_registered(config, hidden)`：应用隐藏名单 → 应用配置 → 记下 `userId/vpid/packageName` → `LOGI("link: registered as pid=%d (%s, userId=%d)")` → 把 outbox fd 交给服务端（失败只 `LOGW`，退回内联）。
- 之后每 **100ms** 检查一次 `renegotiate` / `closed`。
- 断开 → 关连接、`usleep(200ms)`、重连（服务端可能重启了）。

`client_start` 是幂等的：重复调用时如果线程已经在跑，就只换 `dispatch` / `on_registered`，并在已连接的情况下置 `renegotiate` 让后台线程用新身份重连一次。这条路径用于"Java 侧补全了身份之后主动重注册"。

### fork 处理

fork 只复制**调用线程**。子进程里 link 的后台连接线程根本不存在，但 `ClientState::thread_started` 会被原样继承成 `true` —— 子进程再走到 `client_start()` 会直接 `return true`，永不建线程，于是**永远注册不上**。这是真机上"只显示了 4 个进程"的一半原因（另一半是 exec 没注入，见下）。

修法：

```cpp
// link/link_socket.cpp:1116 的 on_fork_child 注册点
pthread_atfork(nullptr, nullptr, &on_fork_child);
```

- 注册单飞用 `std::atomic<bool>` 的 CAS 保证（`ensure_atfork_registered()`）。
- 只注册 **child handler**（`prepare` / `parent` 传 `nullptr`），因为我们本来就不需要协调任何锁。
- `on_fork_child()`：取旧状态 → `new ClientState` → 只拷 `seed` / `dispatch` / `on_registered` / `running` → `seed.pid = getpid()` → `forked = true` → 继承来的 fd 直接 `close()` 并置 `-1` → 换槽 → 若 `running` 为真则起新线程。
- `client_loop` 开头若 `forked` 为真，先 `usleep(150ms)`：fork + exec 是绝对主流，子进程通常在微秒级就 exec 掉了，先等一下可以避免给一个马上要消失的 pid 注册再注销。
- `client_state()` 按 `client_state_pid()` 做惰性兜底（`reset_client_state_after_fork`），覆盖"atfork 那一刻旧线程正持锁"之类的边角情况。

**绝不 lock 旧状态的互斥锁**：旧锁可能正被一个已经消失的线程持有，`lock()` 会永久卡死。

`link_client.cpp` 的 `State` 同理：pid 变了就换新的，**丢弃 `service` 端点、共享区**（它们属于父进程），只继承 `info` / `config` / `hidden_count`。

### exec 子孙的处理

`Bcore/box-native/src/main/jni/io/hooks_exec.cpp` 的 `hooked_execve` 负责给 exec 出来的程序注入 shim。原判定只按路径：

```cpp
request.inject_guest = program_is_guest || interpreter_is_guest;
```

虚拟应用是由 zygote fork 出来的，它的环境里**没有 `LD_PRELOAD`**（`libvmpreload.so` 是 `System.loadLibrary` 通过 `DT_NEEDED` 拉进来的），所以它 exec 的 `/system/bin/sh` / `logcat` / `grep` / `toybox` 路径都不在虚拟树里，上面两个条件都不成立 → 不注入 → 这些进程既不会被重定向，也注册不到宿主。

修法（`hooks_exec.cpp:305`）：

```cpp
const RedirectSnapshot *snapshot = redirect_snapshot();
const bool virtual_process =
        snapshot != nullptr && snapshot->internal_prefix[0] != '\0';
...
request.inject_guest = program_is_guest || interpreter_is_guest || virtual_process;
```

语义：**虚拟进程的子孙一律视为同一条链上的进程**，只继承一个 `BOX_VPID`（父子共享同一虚拟进程槽位）。exec 之后构造函数重跑模块，link 凭这个 vpid 重新注册并取回同一份 clientconfig —— 于是 `sh` 也会出现在宿主的"已注册进程"列表里，且目录前缀与父进程一致。

### 服务端启动顺序

```java
// Bcore/src/main/java/xin/micro/blackbox/server/link/LinkEncapsulation.java
public static void init() {
    if (!ProcessCore.getInstance().isServerProcess()) return;  // 只有 :black 有注册表
    if (!LinkNative.isLoaded()) { /* libbmlink 不可用，整条功能关闭 */ return; }

    LinkNative.installResolvers();            // 必须先装：第一个注册上来的进程就用到
    LinkEncapsulation.pushLibrarySets();      // 四份表一次下发（隐藏 / 自身 / shim / 目录）
    if (!LinkNative.startSocketServer()) return;
    pushDefaultConfig();                    // 兜底配置 + 运行期改配置的入口
    initialized = true;
}
```

调用点在 `BlackBoxCore` 里，位于 `DaemonService.start` 之后、`BAppClient` 的 `ClientMain.init()` 之前；`BLinkManagerService.systemReady()` 还会再调一次（幂等）。

名单不再有第二份：`LinkEncapsulation` 的 `HIDDEN_LIBRARIES` / `SELF_LIBRARIES` / `SHIM_LIBRARIES` / `OWNED_DIRECTORIES` 就是**唯一权威**，native 侧的 `class box::Config`（`config/config.h`）只有一份「service 还没连上时」的编译期兜底表（见 [框架名单](#框架名单隐藏--自身--shim--自有目录)）。之后注册的进程在注册回包里**直接**收到它，不需要额外再推一次。

### 连接断开

客户端进程消失（正常退出、`SIGKILL`、OOM）时服务端的 read 线程收到 EOF：

1. `close_connection()` → 唤醒所有等待中的 `Pending`（`ok = false`）。
2. `on_peer_gone(pid)` → 从注册表摘掉该 pid、`shm::destroy` 它的 inbox / outbox。
3. 之后 `service_quit(pid)` / `service_invoke_client(pid, ...)` 对这个 pid 会返回 0 / false（`server_has_peer` 先判）。

`service_shutdown()` 的顺序是先锁外 `sock::server_stop()`（它会回调 `on_peer_gone`），再 `removed.swap(s.clients)` 释放剩余区域。反过来的话 `on_peer_gone` 会遍历一个正在被清空的表。

## 下发能力

### 远程自杀

```java
LinkNative.quit(pid)      // 单个；pid <= 0 广播
LinkEncapsulation.quitAll()
```

native 侧 `service_quit`（`link_service.cpp:807`，文件在 `Bcore/src/main/jni/link/`）：锁内按 `pid <= 0 ? 全部 : 该 pid` 挑出目标快照 → 锁外逐个 `sock::server_request(pid, kSockQuit, {}, &reply, 200)`。

注意"广播"只是**在循环里逐个单播**，不是让某一条连接上的对端去转发 —— 每条连接只对应一个进程，转发没有意义，也会把不该杀的进程杀掉。

客户端收到后（`link/link_client.cpp` 的 `dispatch`，`kSockSetHiddenLibraries` 分支从 `:300` 起）：

1. 先写好 `kOk` 回包；
2. `schedule_quit()`：起一个 detached 线程（64KB 栈），`usleep(100ms)` 后 `kill(getpid(), SIGKILL)`；
3. 本函数立刻返回，让读线程把回包写出去。

**先回包再退出**是关键：如果先 `SIGKILL` 就永远收不到确认，服务端只能等满超时。

让进程自己被杀而不是宿主 `Process.killProcess(pid)` 的好处：不依赖宿主是否有权限、不会被虚拟 AMS 拦下，而且 exec 出来的 `ls` / `sh` 也能收到（它们同样注册在案）。

`ProcessRecord.kill()` 优先走这条路：

```java
// Bcore/src/main/java/xin/micro/blackbox/server/ProcessRecord.java:90
if (LinkNative.isLoaded() && LinkNative.quit(pid) > 0) {
    return;
}
Process.killProcess(pid);   // 没有注册记录时才直杀
```

### 框架名单（隐藏 / 自身 / shim / 自有目录）

名单以前散落在四处硬编码（旧 `hook/self_libraries.h` 的 `kSelfLibraries`（该头已随 `hook/` 扁平化删除，判定改走 `Config::is_self_library()`）、`hide/hide_init.cpp`
的 `kHiddenLibraries`、`io/exec_shim.cpp` 的 `kShimLibraries`、Java 侧
`LinkEncapsulation.DEFAULT_HIDDEN_LIBRARIES`），另有三份重复的「框架自有目录」。任何一处漏改都会
造成两类事故：漏在 self 名单里 → PLT 后端给自己打 GOT 补丁 / syscall 把注入库当访客 so 插桩；
漏在 hidden 名单里 → maps 与 `dl_iterate_phdr` 里留下注入痕迹。

现在**权威名单只有一份**：Java 侧 `LinkEncapsulation`（`HIDDEN_LIBRARIES` /
`SELF_LIBRARIES` / `SHIM_LIBRARIES` / `OWNED_DIRECTORIES`），在子进程注册时随回包下发，
native 侧落在 `class box::Config`（`config/config.h`）的不可变快照里。

| 表 | 内容 | 谁在用 |
|---|---|---|
| hidden | 短名（`vmcore` / `libvmcore.so` 等价） | `hide/map_hider` 行过滤器、`hide/phdr_hider` 枚举过滤、`hide_init` 的 memory hider |
| self | so 全名 | PLT 后端的 `bytehook_add_ignore`、`syscall_scan` 的访客 so 判定 |
| shim | so 全名 | `io/exec_shim` 的 APK 解包表（访客进程 `LD_PRELOAD` 依赖它） |
| directories | 目录前缀子串 | `syscall_scan` / `bytehook_backend` / `phdr_hider` 的「框架自有目录」判定 |

```java
LinkEncapsulation.pushLibrarySets()               // 四份表一次下发（init 里自动调）
LinkEncapsulation.setHiddenLibraries(List<String>)// 只换 hidden 一桶，整份替换
LinkNative.setLibrarySets(hidden, self, shim, directories)  // null 桶 = 不下发
```

三处生效：

1. **注册回包里直接带**：新注册的进程第一次就拿到当前四份表，不需要额外一次往返
   （回包字段是 `i32 hasSets` + `LibrarySets`，见下）；
2. **`service_set_library_sets`**（`kSockSetLibrarySets`）/ `service_set_hidden_libraries`
   （`kSockSetHiddenLibraries`）：记住并广播给所有已注册进程；
3. **客户端 `Link::set_library_sets()`**：发布进 `box::Config`，再接管 hide 的两个挂点 ——
   - `Hide::set_maps_line_filter(&maps_line_filter)`：`/proc/self/maps`、`smaps` 的**文本视图**；
   - `Hide::set_extra_disguise_matcher(&extra_disguise_matcher)`：`dl_iterate_phdr` 的**枚举视图**。
   - 挂完再 `Hide::verify_map_view()` 自检；**失败只 `LOGE`，没有降级开关可拨**（`set_map_hider_enabled` 已删除）。

线上格式：`i32 presence 掩码` + 只对置位的桶写一份 `string[]`（`kLibrarySetHidden` /
`kLibrarySetSelf` / `kLibrarySetShim` / `kLibrarySetDirectories`）。
**没有标志 = 这一桶保持对端当前值**，有标志且为空 = 显式清空 —— 两者必须能区分，否则
一次「只下发隐藏名单」会把对端的 self/shim 表清空。

名字归一在发布时做一次（去目录、去 `lib` 前缀、去 `.so` 后缀），查询侧只做 `strcmp`。
快照是定长数组（`kMaxLibraries=64` / `kMaxDirectories=16`），读路径（maps 过滤器、
`dl_iterate_phdr` 回调、GOT 过滤、svc 扫描）**无锁、无分配、无系统调用**；发布用
「整份填好再换指针」，旧快照永不释放（`vfork` 出来的子进程可能还在读它）。

`Config::set_publish_listener()` 注册了一个发布监听者给 PLT 后端：运行期新增的自家库会补一次
`bytehook_add_ignore`，否则它会被当成访客 so 打补丁。

hide 模块没装成行过滤器时（`has_map_read_hook()` 为 false），名单仍然被记录下来，但
`/proc/self/maps` 视图藏不住，`LOGW` 并返回 0。

### 运行时配置

```java
LinkEncapsulation.setRemoteConfig(userId, vpid, packageName,
                            internalPrefix, externalPrefix, hostPackage)
```

**正常情况下每个进程的配置由 `resolveConfig` 现算**：`BEnvironmentX.getVirtualRoot()` / `getExternalVirtualRoot()` / `ProcessCore.getHostPackageName()` 逐个虚拟应用算出来 —— 因为每个虚拟应用的目录前缀不同，**不能用一份全局配置**。`setRemoteConfig` 的这份只是"解析器算不出来时的兜底值"，同时也是**运行期改配置的入口**。

native 侧 `service_set_remote_config` 分三步（对应"死锁规避"第 3 条）：锁内记录兜底值 + 抓 `(pid, 身份)` 快照 → 锁外 `config_for` 算每个进程的最终配置 → 锁内写回注册表 → 锁外逐个 `kSockSetClientConfig` 推送。

客户端 `apply_remote_config`：

```cpp
Io::set_redirect_user_id(...)                 // userId >= 0 时
Io::set_internal_directory_prefix(...)        // 非空时
Io::set_external_directory_prefix(...)
Io::set_host_package_name(...)
Io::refresh_redirect_snapshot();              // 让 io 重定向立刻看到新快照
```

子进程只带 `BOX_VPID`，连上来就能拿到完整 clientconfig（目录前缀 / user id / 宿主包名 / 身份）。ART 进程（zygote fork，没有 `BOX_VPID`）由 Java 侧 `VMCore.native_setVpid(vpid)` 补上同一个入口。

### 互相调用 native 函数

两端各有一张函数表（`link_registry.cpp`，进程私有，不跨进程共享）。跨进程只传 `functionId` + 一段不透明字节，**语义由两侧注册的 handler 自己约定**。

```cpp
// 注册（两端写法一样）
bool register_handler(int32_t function_id, Handler handler);
using Handler = bool (*)(const uint8_t *data, size_t size, std::vector<uint8_t> *reply);
```

**不在这里固定一套结构化参数**是刻意的：调用方与被调用方通常是同一份代码的两个进程（同一个 `.so` 的两个实例），序列化格式交给业务自己定，比固定一套 Parcel 语义灵活，也不必每加一个函数就改协议。

handler 的硬性要求（因为它跑在对端的 socket 读线程上）：

- **可重入**：同一函数可能被并发调用；
- **不阻塞**：一次调用占住该连接的读线程，阻塞会让整条连接上的请求超时；
- **不抛异常**：跨不了 C ABI。

两个方向的入口：

```cpp
// 子进程调服务进程
Link::client_invoke_service(function_id, data, size, &reply);

// 服务进程调子进程
LinkService::service_invoke_client(pid, function_id, data, size, &reply);
```

载荷分派规则（`Bcore/box-native/src/main/jni/link/link_client.cpp` 的 `client_invoke_service` 从 `:145` 起 / `Bcore/src/main/jni/link/link_service.cpp` 的 `dispatch` 从 `:790` 起）：

1. `size > 1024` 且本地 outbox 可用 → `shm::write_record`，消息体里带 `useRegion=1` + `length`。
2. 否则（小载荷 / 环满 / 建不起共享内存）→ `useRegion=0` + 内联 `byte[]`。此时 `size > 64KB` 直接拒绝。
3. 回包同样是这两种形态，由被调方按**它自己的** outbox 决定。
4. 读回包时如果 `useRegion=1`，会校验"从环里取出的记录长度 == 消息体声明的长度"，不一致视为失败并 `LOGW`（说明两端对同一块环的读写下标错位了）。

#### 接入示例

子进程侧注册一个函数（放在 `preload` 模块的初始化里，或任意 native 代码中）：

```cpp
// functionId 由业务自己分配，两端约定好即可（没有全局命名空间）
constexpr int32_t kFunctionReadConfig = 1;

bool on_read_config(const uint8_t *data, size_t size, std::vector<uint8_t> *reply)
{
    // 参数格式由业务自己定；这里假设是空载荷，回两个字串
    Link::Wire::Writer writer;
    writer.string("/data/user/0/xin.micro.blackbox/files/virtual");
    writer.string("com.example.host");
    *reply = std::move(writer.data());
    return true;
}

void my_feature_init()
{
    Link::register_handler(kFunctionReadConfig, &on_read_config);
}

// 回调必须是普通函数指针（InitCallback = void (*)()），不接受 lambda。
// priority 必须晚于 link(0)：注册表要先被 link 建好。
Preload::register_module("myfeature", &my_feature_init, 600);
```

服务进程侧调用它：

```java
byte[] reply = LinkEncapsulation.invokeClient(pid, 1, new byte[0]);
```

反向（子进程调服务进程）则把 `register_handler` 放在 `libbmlink.so` 里、用 `client_invoke_service` 发起。

**注意 `Preload::register_module` 的 priority**：`Link::register_handler` 只是往一个 heap-new 的容器里塞条目，容器本身不依赖 link 线程；但如果你在 handler 里又要发 `Link::client_invoke_service`，那就必须等 link 起来 —— **把 priority 排在 0 之后**（link 现在是 `priority=0`，最先注册，其余模块都在它之后）。另外 `InitCallback` 是 `void (*)()`，**不接受 lambda**（本次重构把 lambda 全清了）。

## Java 层 API

### `LinkNative`（`:black` 进程的 JNI 门面）

`System.loadLibrary("bmlink")`，失败则 `LOADED = false`，整条 link 功能关闭，其它功能不受影响。所有包装方法都 `try/catch Throwable` —— 它在进程启动的关键路径上被调用，**绝不能抛**。

| 方法 | native | 说明 |
| --- | --- | --- |
| `isLoaded()` | — | 库是否加载成功 |
| `installResolvers()` | `native_installResolvers` | 装身份 / 配置解析器，**必须在 `startSocketServer` 之前** |
| `startSocketServer()` | `native_startSocketServer` | 打开 socket 通道（幂等） |
| `getClientCount()` | `native_clientCount` | 已注册进程数 |
| `getClientSnapshot()` | `native_clientSnapshot` | 每项 `"pid,vpid,parentVpid,vuid,userId,packageName,processName"` |
| `setHiddenLibraries(List<String>)` | `native_setHiddenLibraries` | 整份替换 |
| `setRemoteConfig(...)` | `native_setRemoteConfig` | 兜底配置 + 推送 |
| `quit(int)` | `native_quit` | `<= 0` 广播 |
| `invokeClient(int,int,byte[])` | `native_invokeClient` | 反向调用 |
| `release()` | `native_shutdown` | 关闭监听并清空注册表 |

native 方法统一带 `native_` 前缀：Java 包装方法的签名与 native 方法一致，同名同参就是重复定义，加前缀才能区分。

两个 `@Keep` 静态回调由 native 在 socket 读线程上**同步**调用，所以必须快、不能阻塞：

```java
@Keep public static String   resolveClient(int pid);                      // (I)Ljava/lang/String;
@Keep public static String[] resolveConfig(int userId, int vpid, String packageName);
                                                                          // (IILjava/lang/String;)[Ljava/lang/String;
```

`resolveClient` 返回 `"vuid,userId,packageName,processName"`（4 段），不属于任何虚拟应用返回 `null`。`resolveByVpid` / `resolveChild` 返回 `{vpid, parentVpid, vuid, userId, packageName, processName, internalPrefix, externalPrefix, hostPackage}`（9 段）。
`resolveConfig` 返回 `{internalPrefix, externalPrefix, hostPackage}`（3 段），算不出来返回 `null`。

JNI 侧注意：`GetStaticMethodID` 失败**必须 `ExceptionClear`**，否则残留的 `NoSuchMethodError` 会污染后续所有 JNI 调用（`bmlink.cpp` 的 `clear_exception`）。

### `LinkEncapsulation`

服务端的业务门面（`xin.micro.blackbox.server.link.LinkEncapsulation`）：`init()` / `isReady()` / `getClientCount()` / `getClientSnapshot()` / `setHiddenLibraries(...)` / `setRemoteConfig(...)` / `quit(pid)` / `quitAll()` / `invokeClient(...)` / `release()`；另有三个 `@Keep` 回调 `resolveClient(int)` / `resolveByVpid(int)` / `resolveChild(int,int)` 与一个 `onClientGone(int)`。

`init()` 幂等且只对 `:black` 生效 —— **注册表只属于服务进程**。其它进程调用它直接返回。

### `ILinkManager`（跨进程 AIDL）

```aidl
// Bcore/box-share/src/main/aidl/xin/micro/blackbox/server/link/ILinkManager.aidl
String[] getClients();
int getClientCount();
int quit(int pid);
int quitAll();
int setHiddenLibraries(in String[] libraries);
byte[] invokeClient(int pid, int functionId, in byte[] payload);
```

由 `BLinkManagerService extends ILinkManager.Stub implements ISystemService` 实现，注册名 `ServicesNames.LINK_MANAGER = "link_manager"`。注意 `ServicesNames` 的 package 是 `xin.micro.blackbox.share`（文件在 `share/model/` 下但少一层包）。

客户端侧（宿主/访客进程内）不用自己拼 `ProviderCall`：`BLinkManager`（`box-client/.../client/managers/`）已经把它包成 `BlackManager<ILinkManager>`，用法与其它 `BXxxManager` 一致（`BLinkManager.get().getClients()`）。`ILinkManager` 本身在 `box-share` 的 AIDL 产物里，`box-client` 直接可见，不需要反向依赖 `Bcore`。

`quit(0)` 刻意返回 0 而不是广播 —— 广播请用 `quitAll()`，避免"pid 传 0 意外杀掉全部进程"。

AIDL 只能在 `box-share`（`aidl = true`）里，宿主 `Bcore` 模块是 `aidl = false`。

## app 侧「已注册进程」界面

入口：`MainActivity` 的菜单项 `main_link_process` → `LinkProcessActivity`。

```mermaid
graph TD
    A[LinkProcessActivity.refresh] --> B["LinkRepository.getProcesses()<br/>后台线程"]
    B --> C["ProviderCall → BindProvider(VM)<br/>拿到 ILinkManager"]
    C --> D["ILinkManager.getClients()<br/>String[] 每行 7 段"]
    D --> E["LinkProcess.parse<br/>split 逗号 7 段"]
    E --> F["LinkProcessAdapter<br/>主线程渲染"]
    F --> G{用户点「结束」}
    G --> H["ILinkManager.quit(pid)"]
    H --> I["postDelayed(refresh, 500)"]
```

- `LinkRepository` 用 `ProviderCall.callSafely(StubManifest.getBindProvider(), "VM", null, bundle)` + `BundleCompat.getBinder` + `ILinkManager.Stub.asInterface` 拿服务，`volatile` 缓存 + `isBinderAlive()` 校验，所有方法 catch `RemoteException | RuntimeException` 并 `invalidate()` 重取。
- 每行格式 `pid,vpid,parentVpid,vuid,userId,packageName,processName`，由 `native_clientSnapshot` 用 `snprintf` 拼出。`LinkProcess.parse` 用 `split(",", 7)` —— 包名和进程名里不会有逗号，但**进程名可能为空**，所以不能要求切出 7 段以上。
- 列表里会同时出现：虚拟应用主进程、fork 出来的子进程、exec 出来的 `sh` / `logcat` / `grep`。它们走的是**同一条** socket 通道，界面不区分来源。

## 排查

| 日志 | 含义 | 排查方向 |
| --- | --- | --- |
| `link-sock: request 1 to pid X timed out`（每 800ms 刷） | 注册回包没人读 | `start_reader` 是否排在 `client_register` 之前 |
| `link-sock: rejected a connection from uid %d` | 不同 uid 的连接被拒 | 是否跨了用户 / 双开应用 |
| `link-sock: pid %d was rejected with a known identity; giving up` | 服务端认不出这个 pid | `LinkEncapsulation.resolveClient` 是否能在 `BProcessManager` 里查到 |
| `link: pid=%d registered (%s)` | 注册成功 | — |
| `link: the registry is full (512 clients); rejecting pid=%d` | 超过 `kMaxRegisteredClients` | 是否有进程泄漏 |
| `link: unable to push the hidden list to pid=%d` | 下发隐藏名单失败 | 进程可能正好在退出 |
| `link: hide map_hider is not installed` | hide 模块没装上行过滤器 | 检查 preload 顺序（link 必须排在 hide 之后） |
| `link: unable to hand the shared region to the service` | 交共享内存 fd 失败 | 退回内联，功能不受影响 |
| `link-shm: the peer region does not match this protocol version` | 共享内存区域头的 magic / version / capacity 不符 | 两端 so 不是同一次构建（增量更新残留），退回内联 |
| `link: the shared region record does not match the declared length` | 环的下标错位 | 同一方向被两个线程写（SPSC 被破坏） |
| `libbmlink is unavailable; the native link is disabled` | `libbmlink.so` 没打进包 | `Bcore/src/main/jni/CMakeLists.txt` |

## 已知限制

- **同 uid 才能互通**：抽象地址只由 uid 推导，跨 uid 的进程（不同用户、工作资料）连不到一起。这是有意的 —— 它同时充当了访问控制。
- **协议版本靠注册握手校验**：`Link::kProtocolVersion`（`link/link.h:43`，当前 4）随 `kSockRegister` 的首字段上报，服务端不符回 `kErrVersion`。改线格式（v1 的 `hasIdentity+ClientInfo` → v2 的 `version+vpid`、回包追加 `ClientInfo`；v3 的回包把「隐藏名单」升级成 `LibrarySets`；v4 精简 `ClientInfo`（去掉 `uid`/`baseVUid`、加 `parentVpid`）并在注册请求里加 `isChild`）**必须抬这个常量**。共享内存区域头另有一套 `kRegionVersion`：不一致时 `attach()` 失败（`LOGW("link-shm: the peer region does not match this protocol version")`），数据面退回内联，控制面照常工作；改 `Link::Shm::kRegionCapacity` 也必须同时抬 `Link::kProtocolVersion`（见 `link/link.h` 的 `class Shm` 注释）。
- **`kMaxRegisteredClients = 512`**：超过就拒绝新注册。正常使用远达不到。
- **单条载荷上限 64KB**：单次函数调用的参数与返回值都受此限制。需要更大就自己分片。
- **共享内存 256KB / 方向**：环满时 `write_record` 返回 false，调用方退回内联；不会阻塞等待。
- **uid 相同的恶意进程也能连上来**：`SO_PEERCRED` 只保证 uid 相同。同一 uid 下的其它进程伪装成虚拟应用是可能的 —— 这个模型假设同 uid 内的进程互相信任（与 Android 本身的 uid 隔离模型一致）。

## 相关文件

- native 源码（两端共用 + 访客侧）：`Bcore/box-native/src/main/jni/link/`
- native 源码（service 侧专属）：`Bcore/src/main/jni/link/`（`link_service.*` 的 `class box::LinkService` / `link_ancestry.*` 的 `class box::Ancestry`）
- 客户端入口：`Bcore/box-native/src/main/jni/preload.cpp`、`io/hooks_exec.cpp`
- 服务端 JNI：`Bcore/src/main/jni/bmlink.cpp`、`Bcore/src/main/jni/CMakeLists.txt`
- Java：`Bcore/src/main/java/xin/micro/blackbox/server/link/{LinkNative,LinkEncapsulation,BLinkManagerService}.java`
- AIDL：`Bcore/box-share/src/main/aidl/xin/micro/blackbox/server/link/ILinkManager.aidl`
- 客户端门面：`Bcore/box-client/src/main/java/xin/micro/blackbox/client/managers/BLinkManager.java`（`extends BlackManager<ILinkManager>`，`getClients()` / `getClientCount()` / `getClientList()` / `quit(pid)` / `quitAll()` / `setHiddenLibraries(...)` / `invokeClient(...)`，另带 `Client` 解析视图）
- app：`app/src/main/java/xin/micro/blackboxa/data/{LinkRepository,LinkProcess}.java`、`view/link/`
- 混淆规则：`gradle/consumer-rules.pro`（6 条 `-keep`，JNI 按名字查找，R8 改名会直接断）
