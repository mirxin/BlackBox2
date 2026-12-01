# 07 · Native link 通道（`link/`）

> 本文讲 `Bcore/box-native/src/main/jni/link/` 与 `Bcore/src/main/jni/link/`：native↔native 的注册与互调通道。**它完全不走 binder。** 这是 Native 层唯一跨进程组件，也是**最先注册**的模块（`priority=0`，见 [01-overview.md](./01-overview.md)）。完整版设计见 [../../link.md](../../link.md)。

## 为什么无 binder（开头必须先讲清）

link 要做的是「宿主 `:black` 服务端 ↔ 访客原生进程」的 native↔native 通信。DEVELOPER.md 写得很直白：

> 「native 中使用了 **vmproload 覆盖 AndroidAPP 与原生 ELF 的直接执行** 所以 **有些进程里是没有 java space 的**」

这正是根因 —— `libvmpreload.so` 被 `LD_PRELOAD` 进访客**所有子进程**，包括纯原生 ELF 直接执行产生的进程，它们**没有 ART / 没有 Java space**。而 native 侧要当 binder 服务端有四条硬障碍（[../../link.md](../../link.md) §设计取舍）：

1. `AIBinder_fromJavaBinder` / `AIBinder*` 需要 **ART**；NDK `libbinder_ndk.so` 只 API 29+ 且没有 `ABinderProcess_*`；
2. 向 `servicemanager` `addService` 需要**权限**（访客进程没有）；
3. **binder 句柄不能通过 `SCM_RIGHTS` 传递**；
4. fork 继承的 `/dev/binder` 是 per-open 的，子进程**不可复用**。

> 补充：`Android binder 在 link 里仍用在 Java 层`（app 主进程经 `BindProvider` + `ILinkManager` AIDL 找服务），**link 自己的 native↔native 链路完全不用 binder**。访客侧没有任何 Java 代码。

于是控制面选 **AF_UNIX `SOCK_SEQPACKET`**，数据面选**共享内存 + fd 传递**。

## 职责 / 定位

- 访客 `libvmpreload.so` 的 constructor 跑起来后，向宿主注册自己（报 pid / 进程名 / 包名），拿回 `Link::RemoteConfig` + 隐藏名单；
- 宿主可下发「远程自杀」、隐藏 so 列表、运行期配置，可双向调用注册在 `link_registry` 的 native 函数；
- 与 [04-hide.md](./04-hide.md) 的关系：link 注册完接管 hide 的 **maps 行过滤器**，把宿主下发的隐藏名单注入视图层；
- 与 [03-io-redirect.md](./03-io-redirect.md) 的关系：`Io::hooked_execve` 的 `inject_guest` 必须考虑虚拟进程，构造 `LD_PRELOAD` 的 env 由此模块消费。

## 两端布局

```
 访客进程 (libvmpreload.so, 无 Java space)          宿主 :black (libbmlink.so + Java)
 ┌──────────────────────────────────────┐          ┌──────────────────────────────────┐
 │ Preload::run()                        │          │ LinkEncapsulation.init()         │
 │   └ link priority=0 preload_init()    │          │   └ LinkNative.nServiceStart()   │
 │       ├ Sock::client_start(seed)      │          │       ├ LinkService::service_socket_start() │
 │       ├ start_reader()  ← 先启动     │  AF_UNIX │       ├ accept_loop()           │
 │       ├ client_register() ← 后发     │ ◄──────► │       └ read_loop()/dispatch     │
 │       └ outbox 共享内存 + client_loop│ SOCK_    │                                  │
 │ 子孙进程 exec 后 constructor 重跑   │ SEQPACKET│ installResolvers (JNI 回调)      │
 └──────────────────────────────────────┘          └──────────────────────────────────┘
          ▲ SO_PEERCRED(pid)                                  │ resolveClient / resolveConfig
          └──────────────────────────────────────────────────┘
```

## 控制面 / 数据面

| 面 | 机制 | 关键值 |
|---|---|---|
| **控制面** | AF_UNIX `SOCK_SEQPACKET`，**抽象命名空间地址 `\0blackbox.link.<uid>`**（`kAddressPrefix = "blackbox.link."`，`link/link_socket.cpp:54`） | 地址**只由 `getuid()` 推导，不需任何环境变量**（`snprintf(name, ..., "%s%d", kAddressPrefix, uid)`，`link_socket.cpp:118`）；`SOCK_CLOEXEC`（`link_socket.cpp:133`，exec 出的子孙绝不继承连接） |
| **数据面** | 每端 **256KB 共享内存环** + `SCM_RIGHTS` 传 fd | `Link::kInlineLimit = 1024`（`link/link.h:118`）：**超过才走**共享内存/fd 传递；小消息直接随包走 |
| **共享内存** | `class Link::Shm` | `kRegionCapacity = 256*1024`、`kRegionHeaderSize = 4096`、`kRegionSize = 头部 + 数据区`、`kRegionMaxRecord = kRegionCapacity - 4`（`link/link.h:475` 起）；记录 = `u32 length` + 数据；`__atomic_load_n/__atomic_store_n` acquire/release（`link_shm.cpp:107/:112`），**不用 `PTHREAD_PROCESS_SHARED`**（bionic robust mutex 在低版本是坑）；fd 用 `syscall(__NR_memfd_create, MFD_CLOEXEC)`（`link_shm.cpp:55`；API 30 才有 libc 包装而 minSdk 是 23），失败退 `open("/dev/ashmem")`（`:64`） |

## 身份与配置（由宿主解析，客户端不宣告）

```
客户端发 kSockRegister（isChild 决定报自己还是父进程的 vpid）
        │
        ▼
服务端 SO_PEERCRED → pid           (link_socket.cpp:885)
        │
        ├─ VpidResolver: LinkEncapsulation.resolveByVpid(vpid) → findProcessByVpid
        ├─ ChildResolver: LinkEncapsulation.resolveChild(parentVpid, pid)
        ├─ ClientResolver: LinkEncapsulation.resolveClient(pid) → findProcessByPid
        └─ 拿不到 → 沿 /proc/<pid>/stat 的 ppid 链找祖先 (Bcore/src/main/jni/link/link_ancestry.cpp 的 box::Ancestry)
        │
        ▼
RemoteConfig 由 ConfigResolver **当场算**（不是客户端发来的）
```

> `link/link.h` 里 `kSockRegister` 的注释点明：`Link::RemoteConfig` 与隐藏名单**刻意随 `kSockRegister` 的回包一起返回** —— 本函数跑在对端连接读线程上，若再发一次同步请求，回包没人读、必然等满超时。

## 事务码表（`class Link` 内的 `enum SockCode : uint32_t`，`link/link.h:49`）

| 码 | 常量 | 含义 |
|---|---|---|
| `0` | `kSockReply` | 回复消息专用（socket 内部使用），业务不直接发 |
| `1` | `kSockRegister` | 注册；**回包带 `RemoteConfig` + 隐藏名单** |
| `4` | `kSockInvoke` | 调用 `link_registry` 里注册的 native 函数 |
| `5` | `kSockQuit` | 服务端下发「自杀」（`link_client.cpp:96` 的 `quit_thread` 里 `kill(getpid(), SIGKILL)`，先 `usleep(100ms)` 让回包写完） |
| `6` | `kSockSetHiddenLibraries` | 下发需隐藏的 so 列表（只换 hidden 一桶） |
| `7` | `kSockSetClientConfig` | 运行期配置 |
| `8` | `kSockAttachRegion` | 附加共享内存区（附带 `SCM_RIGHTS` 传一个 fd） |
| `9` | `kSockSetLibrarySets` | 下发整份框架名单（hidden / self / shim / directories） |

- `enum ResultCode`（`link/link.h:84`）：`kOk=0` / `kErrUnavailable=-1` / `kErrBadArgument=-2` / **`kErrTooLarge=-3`** / `kErrRemote=-4` / `kErrPermission=-5` / `kErrVersion=-6`；
- 容量（`link/link.h:95-114`）：`kMaxProcessName=128` / `kMaxPackageName=256` / `kMaxPrefix=512` / `kMaxHiddenLibraries=64` / `kMaxOwnedDirectories=16` / `kMaxDirectoryLength=512` / `kMaxLibraryName=128` / `kMaxWireString=1024` / `kMaxRegisteredClients=512` / **`kMaxPayload = 64*1024`** / `kInlineLimit = 1024`；
- `LibrarySets` 的 presence 位：`kLibrarySetHidden=1<<0` / `Self=1<<1` / `Shim=1<<2` / `Directories=1<<3`（`link/link.h:101-104`），未置位的桶表示「这一桶不下发、对端保持当前值」；
- **没有 unregister、没有 pull-config**：配置只能由注册回包或服务端下发（`kSockSetClientConfig` / `kSockSetLibrarySets`）给，客户端不主动拉。

## `link_registry`：native 函数互调

`Link::Handler` / `Link::register_handler` / `Link::dispatch_handler`（声明 `link/link.h:602`/`:605`/`:608`，实现 `link_registry.cpp:43`/`:58`）：

```cpp
using Handler = bool (*)(const uint8_t *data, size_t size, std::vector<uint8_t> *reply);
bool Link::register_handler(int32_t function_id, Handler handler);
bool Link::dispatch_handler(int32_t function_id, const uint8_t *data, size_t size,
                            std::vector<uint8_t> *reply);
```

- `dispatch_handler` **取 handler 时不持锁调用** —— handler 里可能再次注册/注销，持锁会自锁；空载荷时传 `&kEmpty` 非空指针（业务侧常直接 `data[0]`，传 `nullptr` 容易踩空）；`!ok` 时清空 reply。
- `registry_mutex()`（`link_registry.cpp:22`）/ `registry()` 用 `static T* = new T()` 放堆上**永不析构** —— 与 [01-overview.md](./01-overview.md) 的 `preload.cpp` 同理：静态析构器在 fork 父子各跑一遍会踩 bionic FORTIFY `"pthread_mutex_destroy called on a destroyed mutex"` → 退出码 134。
- **超过 `kMaxPayload` 回 `kErrTooLarge` 不截断**（`link_client.cpp:399` 对 reply，`:155`/`:188` 对入包）。

## `link_hidden`：隐藏名单下发

`link/link_hidden.cpp:60-61` 注册两个挂点，`:65` 检查 read hook，`:78` 自检：

```cpp
Hide::set_maps_line_filter(&maps_line_filter);
Hide::set_extra_disguise_matcher(&extra_disguise_matcher);

if (!Hide::has_map_read_hook()) {
    LOGW("link: hide map_hider is not installed; %zu hidden libraries recorded "
         "but /proc/self/maps views stay visible", applied);
    return 0;
}
if (!Hide::verify_map_view()) {
    LOGE("link: hide map view is inconsistent after applying %zu filter(s)", applied);
}
```

- `set_maps_line_filter` 接 [04-hide.md](./04-hide.md) `map_hider` 的行过滤器（运行期名单，权威来源是宿主 `LinkEncapsulation`，落点 `box::Config`）。行过滤器实现本身也只查 `Config::is_hidden_library()`，**不自己维护名单**；
- `set_extra_disguise_matcher` 接 `phdr_hider` 的额外伪装判定；
- **失败没有降级开关可拨**：hide 的行为在编译期固定（`set_map_hider_enabled(false)` 已删除），自检失败只 `LOGE` 并继续 —— 名单已发布，返回值仍按已生效条目数上报；
- `Link::set_hidden_libraries()`（`:88`）调 `Config::publish_hidden()`，`Link::set_library_sets()`（`:95`）调 `Config::publish()`，两者共用 `apply_published()`。

## 构建分目录（AGENTS_MEMORY §8 变更）

**这一点最容易搞错**：link 的源码按「谁编进哪个 so」拆到两个目录。

| 目录 | 编进 | 内容 |
|---|---|---|
| `Bcore/box-native/src/main/jni/link/` | **`libvmpreload.so`**（访客） | `BOX_LINK_SOURCES` 5 个：`link_registry` / `link_hidden` / `link_client` / `link_socket` / `link_shm`，**外加两端共用的唯一头 `link.h`**。`preload.cpp` 用 `Preload::register_module("link", &Link::preload_init, 0)` 注册 |
| `Bcore/src/main/jni/link/` | **只编进宿主 `libbmlink.so`** | `link_service.{h,cpp}` + `link_ancestry.{h,cpp}`（`class box::LinkService` / `class box::Ancestry`）。由 `Bcore/build.gradle` 的 `externalNativeBuild` 编 |

- `Bcore/src/main/jni/CMakeLists.txt` 的 `bmlink` target：`target_include_directories` **2 根**（`${CMAKE_CURRENT_SOURCE_DIR}` + `${BOX_NATIVE_JNI_DIR}`）—— 本次重构**去掉了 `${BOX_NATIVE_JNI_DIR}/link` 那一根**，因为两端共用的头现在只有 `link/link.h`，按 `"link/link.h"` 带目录名引用即可；`BOX_LINK_SOURCES` 里本来就没有 `link/link_ancestry.cpp`（它在 service 侧）；
- 加 **`-Wl,-Bsymbolic`**（`Bcore/src/main/jni/CMakeLists.txt` 末尾）防符号串味：两个库可能同进程同时出现，且编了同一份 `link_registry`/`link_socket`/`link_shm` 的 C++ 符号（同名），不加会串到对方的实现；
- `bmlink.cpp` 的 include 改成 `"config/config.h"` + `"link/link.h"`（带目录名），service 侧自己的头仍按 `"link/link_service.h"` 从 `${CMAKE_CURRENT_SOURCE_DIR}` 解析。

> 即：**`Bcore/src/main/jni/link/` 是 service 侧，已移出 box-native**（AGENTS_MEMORY §8）。两端共用协议/传输/注册表，访客专属 `link_client.cpp` / `link_hidden.cpp`。

## 六条铁律（完整列出）

1. **不能在 socket 读线程里对同一连接发同步请求**。`client_register` 跑在对端连接的读线程上下文，若在那里面再 `request(..., 800)`，回包没人读 → **每次 800ms 超时 → 重连 → 再超时，无限循环**（`link_socket.cpp:744` 附近注释）。这也是「配置随注册回包一起返回」的原因。
2. **客户端读线程必须在发注册请求之前启动**。`link_socket.cpp:747` 的 `start_reader(conn)` 必须排在 `client_register` **之前**；顺序反了注册回包永远没人读。
3. **取锁顺序固定 `mutex → region_mutex`**（`link_client.cpp:41-42`），且**会回调 Java 的函数（`config_for` / `resolve_client`）必须锁外调** —— 回调可能重入或长时间阻塞，持锁会死锁。
4. **`Connection` 用引用计数 `refs` 不用 `unique_ptr`**（`link_socket.cpp:84` `std::atomic<int32_t> refs{1}`）。`find_connection` 返回的是**已 retain 的**引用（`retain_connection` `:94` / `release_connection` `:100`），用完必须 `release_connection`；读线程 `start_reader` 里 `retain_connection`（`:390`）、结束时归还（`:394`/`:356`）。`fetch_sub(...) == 1` 才 delete —— 这是**唯一允许手写 delete 的地方之一**（本次重构把 `std::unique_ptr` 全部去掉，`std::vector<Peer*>` 里的 `Peer` 也是这样：`new Peer()`（`:979`）显式 delete）。
5. **fork 子进程必须重建全部客户端状态**。`pthread_atfork(nullptr, nullptr, &on_fork_child)`（`link_socket.cpp:1116`）的 child handler 换一个新 `ClientState`（`fresh->forked = true`、pid 重取、关掉继承的连接 fd），再起新连接线程；`client_state()` / `state()` 还要按 `getpid()` **惰性校验**。原因：fork 只复制调用线程，后台连接线程在子进程里根本不存在，而 `thread_started` 会原样继承成 `true` → 子进程永远注册不上。**两条都不能 lock 旧状态的互斥锁**（旧锁可能被已消失的线程持有），只做 lock-free 字段拷贝 + 换对象。
6. **`Io::hooked_execve` 的 `inject_guest` 必须把「本进程是虚拟进程」算进去**（`exec/hooks_exec.cpp:247` `request.inject_guest = program_is_guest || interpreter_is_guest || virtual_process`）—— 否则原生 ELF 直接执行的孙进程会丢注入、丢 link 注册。

## Java 入口（仅宿主 / app 侧有，访客侧没有任何 Java 代码）

| 侧 | 类 | 职责 |
|---|---|---|
| service | `Bcore/src/main/java/xin/micro/blackbox/server/link/LinkNative.java` | `System.loadLibrary("bmlink")`；native 方法全 `native_` 前缀（`native_startSocketServer` 等，JNI 符号里 `_` 编码为 `_1`）；三个 **`@Keep` 静态回调** `resolveClient(int)` / `resolveConfig(int,int,String)` / `resolveByVpid(int)` 与 `resolveChild(int,int)` 供 JNI 反调 |
| service | `Bcore/src/main/java/xin/micro/blackbox/server/link/LinkEncapsulation.java` | `init()` 起 `libbmlink.so` 的 `LinkService::service_socket_start`、装 resolvers、`resolveClient(pid)` / `resolveChild` |
| service | `Bcore/src/main/java/xin/micro/blackbox/server/link/BLinkManagerService.java` | AIDL `ILinkManager` 实现，注册名 `ServicesNames.LINK_MANAGER = "link_manager"` |
| app | `app/src/main/java/xin/micro/blackboxa/view/link/LinkProcessActivity.java` | 主菜单「**已注册进程**」界面 |
| app | `app/src/main/java/xin/micro/blackboxa/data/LinkRepository.java` | 查看已注册进程、触发远程自杀（`kSockQuit`） |

> service 侧 native API 全部是 `class box::LinkService` 的静态成员（`service_set_resolver` / `service_set_vpid_resolver` / `service_set_child_resolver` / `service_set_client_gone` / `service_socket_start` / `service_client_count` / `service_clients` / `service_set_library_sets` / `service_set_hidden_libraries` / `service_set_remote_config` / `service_quit` / `service_invoke_client` / `service_shutdown`）；祖先归属是 `class box::Ancestry`（`parent_of` / `find_ancestor`）。旧的 `namespace box::link` / `namespace box::Link::ancestry` 已不存在。

## 硬约束 / 陷阱（速查）

- 新增 `.cpp` 必须同步改 `CMakeLists.txt` 的 `BOX_LINK_SOURCES`（box-native，5 个）或 `Bcore/src/main/jni/CMakeLists.txt`（service 侧）。
- 地址 `\0blackbox.link.<uid>` 只由 `getuid()` 推导，别加环境变量；`SOCK_CLOEXEC` 不能删。
- 注册回包必须一次带齐 `RemoteConfig` + 隐藏名单；读线程先起、注册后发。
- 锁序 `mutex → region_mutex`；回调 Java 锁外；`Connection` 用 `refs` 手动 retain/release。
- `pthread_atfork` child 两条路径都不能 lock 旧锁；`inject_guest` 要算 `virtual_process`。
- `kMaxPayload=64KB` 超限回 `kErrTooLarge` 不截断；`kInlineLimit=1024` 以内走随包、超了才走共享内存/`SCM_RIGHTS`。
- `-Wl,-Bsymbolic` 不能删（同进程两库同名 C++ 符号）。
- **两端共用的头只有 `link/link.h` 一份**；不要再去 include 已删除的 `link_protocol.h` / `link_wire.h` / `link_shm.h` / `link_socket.h` / `link_client.h` / `link_registry.h` / `link_hidden.h`。
- 类型名带嵌套：`Link::Wire` / `Link::Wire::Writer` / `Link::Wire::Reader` / `Link::Shm` / `Link::Sock`；别写成旧的 `box::link::wire::Writer`。

## 延伸阅读

- [../../link.md](../../link.md) — **完整版**：消息帧格式、线程模型、死锁规避、身份解析、fd 传递、生命周期、接入示例、排查
- [../20-java/02-server.md](../20-java/02-server.md) — 宿主 `:black` 服务层、`BLinkManagerService`
- [./04-hide.md](./04-hide.md) — `set_maps_line_filter` / `verify_map_view` / `set_extra_disguise_matcher`
- [./03-io-redirect.md](./03-io-redirect.md) — `exec_env` 的 env 下发与 `inject_guest`
- [../../AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md) — §4.7 link、§8 目录拆分
