# 02-glossary — 术语表

> 读源码撞见不认识的词时查这里。按主题分组，每个词给出**英文/别名 → 含义 → 首次出现/相关文件**，
> 文件路径一律相对仓库根，便于按符号 grep 复核；事实以源码与
> [`AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md) 为准，不臆造不存在的类/方法。
>
> 机制展开：[20-java/03-hook-framework.md](../20-java/03-hook-framework.md)、
> [30-native/README.md](../30-native/README.md)、[40-plugins/README.md](../40-plugins/README.md)。

---

## 一、进程与角色

| 术语 | 英文 / 别名 | 含义 | 首次出现 / 相关文件 |
|---|---|---|---|
| 虚拟化 / 多开 | VirtualApp 风格、应用虚拟化 | 在宿主进程里 Hook 系统服务、替换 `Instrumentation`/`ClassLoader`/`IBinder`，让多个访客 APK 同时运行于同一 App 的进程空间，互不干扰 | `Bcore/src/main/java/xin/micro/blackbox/BlackBoxCore.java`；`README.md` |
| 宿主 (Host) | Host、宿主 App | 真正被安装到系统的 App：包名 `xin.micro.blackboxa64`（namespace `xin.micro.blackboxa`），提供 UI 与虚拟化容器 | `app/build.gradle`；`app/src/main/java/xin/micro/blackboxa/App.java` |
| 访客 (Guest) | Guest、虚拟应用里的 APK | 免安装运行的目标 APK（如酷我、Termux、游戏），其组件/进程都被映射到宿主进程名下 | `AGENTS_MEMORY.md` §1；`Bcore/box-client/src/main/java/xin/micro/blackbox/client/` |
| 虚拟应用 | Virtual App、VApp | 访客 APK 被加载后在框架内的运行实例；其数据目录、组件、进程记录都由框架伪造 | `Bcore/box-share/src/main/java/xin/micro/blackbox/entity/`；`Bcore/src/main/java/xin/micro/blackbox/server/am/` |
| 免安装运行 | 免安装、不安装 APK | 访客 APK 不经过系统 `PackageManager` 安装，由框架解析并直接启动其组件 | `Bcore/src/main/java/xin/micro/blackbox/server/pm/`；`doc/AboutLaunchApk2.md` |
| `Main` / `:black` / `:pN` 进程 | 主进程 / 服务进程 / 访客进程 | 三个运行环境：宿主 UI 主进程 `Main`、服务端 `:black`、访客进程 `:p0`…`:pN`（`ProcessType.BAppClient`）；实际进程名带宿主包名前缀 | `AGENTS_MEMORY.md` §3.1；`Bcore/src/main/java/xin/micro/blackbox/server/BProcessManager.java` |
| `ProcessType` | `Server` / `BAppClient` / `Main` | 进程角色枚举：`Server`=服务进程、`BAppClient`=访客进程、`Main`=宿主主进程 | `Bcore/box-share/src/main/java/xin/micro/blackbox/share/model/ProcessType.java` |
| `isVirtualProcess` | 是否访客进程 | `ProcessCore.getInstance().isVirtualProcess()`，框架各处用它判断「当前是否运行在访客进程」，决定是否注入 Hook | `Bcore/box-client/src/main/java/xin/micro/blackbox/client/hook/HookManager.java`（`init()` / `injectAll()`）；`Bcore/src/main/java/xin/micro/blackbox/BlackBoxCore.java` |

---

## 二、Java Hook

| 术语 | 英文 / 别名 | 含义 | 首次出现 / 相关文件 |
|---|---|---|---|
| Stub 组件 | `StubActivity` / `StubService` / `StubContentProvider` / `StubJobService` / `StubBroadcastReceiver` | 在宿主 `AndroidManifest.xml` 里预先注册的真实组件，用来「占位」并把访客组件的启动请求转发到框架；访客组件本身没装进系统 | `Bcore/box-client/src/main/java/xin/micro/blackbox/client/stub/`（`StubActivity.java` / `StubService.java` / `StubContentProvider.java` / `StubJobService.java` / `StubBroadcastReceiver.java`）；`Bcore/box-client/src/main/java/xin/micro/blackbox/client/StubManifest.java` |
| Hook 注入 | `IInjectHook` / `HookManager` / `injectAll()` | `IInjectHook` 定义 `injectHook()` + `isBadEnv()`；`HookManager` 收集 Injector，`injectAll()` 逐个注入（单条异常只记日志不中断）。**全量 native binder 迁移后只剩 6 个注入器**（`HCallbackStub` / `AppInstrumentation` / `PermissionCacheCompat` + `LockSettingsStub` / `SystemUpdateStub` / `WifiScannerStub` 三个兜底），Binder 服务全部走 `NativeBinderInterceptors.install()` | `Bcore/box-client/src/main/java/xin/micro/blackbox/client/hook/IInjectHook.java`；`.../hook/HookManager.java` |
| `NativeBinderRegistry` / `Interface` | binder 拦截的登记表 | 描述符 → `Interface`（`code → 方法名`、`方法名 → Method`、`方法名 → hook`、`方法名 → 方向表`）。定长 `Interface[128]` 无锁读；`dispatch()` 做「事务号 → 方法名 → 解码 → 跑 hook → 写 reply」，未认领返回 `NOT_HANDLED` 交 native 原样转发 | `Bcore/box-client/src/main/java/xin/micro/blackbox/client/hook/NativeBinderRegistry.java` |
| `NativeBinderInterceptor` | native 的唯一回调入口 | `onTransact(String descriptor, int code, Parcel data, Parcel reply, int argsOffset)`；签名被 native 的 methodID 缓存硬编码固定，改成别的方法名/参数顺序就是 `NoSuchMethodError` | `.../hook/NativeBinderInterceptor.java`；`Bcore/box-native/src/main/jni/binder/binder_java.c` |
| `BinderMethodHook` | 唯一的 hook 基类 | `beforeHook(Object[] args)` 返回非 null = 截断；`returnsNullResult()` 覆写为 true 时 null 也算截断（**`void` 方法必须覆写**）；`isEnable()` 默认 `isVirtualProcess()`。`afterHook` 已删除 | `.../hook/BinderMethodHook.java` |
| `hook/binder/NativeBinderInterceptors` | 全部服务的登记处 | `install()` = 先 `NativeBinderRegistry.install()`（native attach + 装 inline hook），再逐个 `XxxStub.register()`；每组登记单独 `try/catch` | `.../hook/binder/NativeBinderInterceptors.java` |
| `NativeCalls` | ask-real 唯一入口 | `call` / `callQuietly` / `callOn` / `interfaceOf` / `binderOf`；靠 `binder_hook.c` 的**同接口重入闸门**避免递归 —— 同一描述符已在本线程处理中时嵌套 `transact` 直通系统服务 | `.../hook/binder/NativeCalls.java` |
| *（已删除）* `ClassInvocationStub` / `BinderInvocationStub` / `BinderInvocationStubX` / `InvocationBridgeBinder` / `BinderProxy` | 旧的 Java 动态代理体系 | 用 `java.lang.reflect.Proxy` 造「假 `IInterface`」写回 `ServiceManager.sCache` / `IActivityManagerSingleton`，靠 `queryLocalInterface()` 生效。**全量迁移后全部删除**，现行做法是 `NativeBinderRegistry` + `BinderMethodHook` + `NativeCalls` | 旧代码见 git 历史；`doc/proxyX-readme.md` 仅存档 |
| *（已删除）* `MethodHook` / `hook/base/**` | 旧的方法级钩子 | `MethodHook` 基类 + 14 个 `*MethodHook` 子类（`ReplaceCallingPkgMethodHook` / `ResultStaticMethodHook` / `StaticMethodHook` …）。语义现在由各 Stub 内部的 `BinderMethodHook` 子类（`ReplaceFirstPkgHook` / `ConstantHook` / `ForwardHook` …）+ `MethodParameterUtils` + `NativeCalls` 承担 | 旧代码见 git 历史；对照表见 `docs/struct/20-java/04-hook-proxies.md` |
| `java.lang.reflect.Proxy` | Java 动态代理（CheckJNI abort 风险） | Proxy 生成类的 `ArtMethod.dex_method_index` 来自接口 dex，但 dex cache 被设成 core-oj；`GetShorty()` 索引到无关方法 → JNI `CallXxxMethodV` 签名不匹配 → **ART CheckJNI abort / SIGABRT**。硬规则：绝不能把 Proxy 壳写进 `IActivityManagerSingleton` / `ServiceManager.sCache` / `queryLocalInterface()` 或跨 JNI 传递。**当前项目已结构性规避**（拦截在 native 层） | `AGENTS_MEMORY.md` §3.3；`Bcore/box-client/src/main/java/xin/micro/blackbox/client/hook/NativeBinderRegistry.java`（类注释有完整推导） |
| `ServiceManager.sCache` | 系统服务缓存 | 隐藏 API `android.os.ServiceManager` 里的服务 Binder 缓存 Map。框架现在**只在服务缺失兜底时**往里写真实 `Xxx.Stub` 匿名子类（`LockSettingsStub` / `SystemUpdateStub` / `WifiScannerStub`），不再写任何 Proxy | `Bcore/android-mirror/src/main/java/android/os/ServiceManager.java`；`.../hook/proxies/system/` |
| `IActivityManagerSingleton` | AMS 单例 | `ActivityManager` 内部的 `Singleton<IActivityManager>`。**框架不再替换它** —— 里面装的就是系统原本的 `IActivityManager$Stub$Proxy`，拦截发生在 `IPCThreadState::transact` | `Bcore/android-mirror/src/main/java/android/app/ActivityManagerOreo.java`；`.../hook/proxies/am/ActivityManagerStub.java` |
| AIDL / IBinder / Parcel / `argsOffset` / transact code | Binder 编解码 | 跨进程接口与序列化。`writeInterfaceToken`/`enforceInterface` 是 native，非 RPC 事务先写 3 个 int32 头再写 `String16` 描述符（只 `readString()` 会错 12 字节）。`argsOffset` 是 native 已算好的「第一个参数相对 data 起点的偏移」，Java 侧据此 `setDataPosition` 后直接 `decodeArgs` | `AGENTS_MEMORY.md` §3.4；`Bcore/box-share/src/main/aidl/`；`.../hook/AidlParcelCodec.java`；`Bcore/box-native/src/main/jni/binder/binder_parcel.c` |
| `hiddenApiBypass` / `@hide` / `android-mirror` | 隐藏 API 绕过 / 反射镜像 | `HiddenApiBypass.addHiddenApiExemptions("")` 放开隐藏 API 反射；`@hide` 是 AOSP 中不对 SDK 暴露的类/方法；`android-mirror` 模块用 `RefClass`/`RefMethod`/`Singleton` 把这些隐藏 API 包成「编译期可见」的镜像 | `Bcore/src/main/java/xin/micro/blackbox/BlackBoxCore.java`（`addHiddenApiExemptions`）；`Bcore/android-mirror/src/main/java/`；`app/build.gradle`（`org.lsposed.hiddenapibypass:hiddenapibypass:6.2`） |

---

## 三、Native 机制

| 术语 | 英文 / 别名 | 含义 | 首次出现 / 相关文件 |
|---|---|---|---|
| `LD_PRELOAD` | 动态链接器预加载 | native 注入方式：`libvmpreload.so` 经 `LD_PRELOAD` 进访客原生进程及其 exec 子孙；`vm_preload_init()` 是 `constructor`，只由 `BOX_VPID` 门控 | `Bcore/box-native/src/main/jni/preload.cpp`；`Bcore/box-native/src/main/jni/exec/exec_env.cpp`；`AGENTS_MEMORY.md` §4.1 |
| `libvmpreload.so` / `libvmcore.so` / `libbmlink.so` | 三个 .so | `libvmpreload.so` = config+hook+common+io+exec+hide+syscall+crc+link+preload 全量（进访客进程，10 组 `BOX_*_SOURCES`）；`libvmcore.so` = 仅 `vmcore.cpp`（4 个 JNI）+ `lsplant/` 4 个 cpp，靠 `DT_NEEDED` 依赖 vmpreload；`libbmlink.so` = 宿主 `:black` 侧的 native link 服务端（`Bcore/src/main/jni/`） | `Bcore/box-native/src/main/jni/CMakeLists.txt`（`add_library(vmpreload …)` / `add_library(vmcore …)`）；`Bcore/src/main/jni/CMakeLists.txt`（`add_library(bmlink …)`）；`docs/link.md` |
| `DT_NEEDED` | ELF 依赖项 | `libvmcore.so` 通过 `DT_NEEDED` 依赖 `libvmpreload.so`，因此 `System.loadLibrary("vmcore")` 时 preload 库随之进入 vapp 进程（zygote fork 出的进程环境里本没有 `LD_PRELOAD`） | `Bcore/box-native/src/main/jni/CMakeLists.txt`；`AGENTS_MEMORY.md` §4.7 / §4.8 |
| PLT hook / inline hook | `ByteHook`、`LSPlt`(PLT/GOT) / `Dobby`、`ShadowHook`(inline) | 两种 hook 后端：PLT 改 GOT 槽（不改代码字节，拦不住库内直调/dlsym 指针）；inline 改函数入口字节。`class box::Hook` 内两个独立 `static constexpr` 单选常量（**编译期固定，运行期没有开关**），当前 `Hook::kInlineFramework = InlineFramework::kDobby` + `Hook::kPltFramework = PltFramework::kBytehook`（PLT 优先、`force_inline` 点与 PLT 不可用时走 inline） | `Bcore/box-native/src/main/jni/hook/hook.h`（常量与 `class Hook`）；`Bcore/box-native/src/main/jni/hook/hook_backend.cpp`（分发器）；`Bcore/box-native/src/main/jni/hook/{dobby,shadowhook,bytehook,lsplt}_backend.cpp`（四个后端，平铺无子目录）；`AGENTS_MEMORY.md` §4.2 |
| `Hook::Slot` / `Hook::Once` / `force_inline` | 发布槽 / 一次性安装 / 强制 inline | `Hook::Slot` 是 `struct { std::atomic<void *> fn; }`（**不是模板**，旧的 `template <typename Fn> class HookSlot` 已删除），取值走 `Hook::slot_get()` / `Hook::slot_get2()` / `Hook::slot_available()`，发布走 `Hook::slot_publish()` / `Hook::publish_to_slot()`（未发布时取到 nullptr，调用方走裸 syscall 兜底，没有 `hook_call.h` 的 `dispatch()` 了）；`Hook::Once` 区分「正在安装/已完成」，安装期重入不死锁；`force_inline` 让该符号只走 inline（进程级必拦的 `mprotect`/`__loader_dl_iterate_phdr`） | `Bcore/box-native/src/main/jni/hook/hook.h`（`Hook::Slot` / `Hook::Once` / `Hook::Install` 全在这一个头里）；`Bcore/box-native/src/main/jni/hook/hook_backend.cpp`；`Bcore/box-native/src/main/jni/hook/libc_hook.cpp` |
| `svc #0` / instrumentation / AOB 扫描 | raw syscall 观察点 / DobbyInstrument / Array-Of-Bytes | 应用 SO 里内联的 `svc #0` 指令；`BinarySyscallFinder` 回溯 `x8` 的 movz/movk/movn 识别号，`DobbyInstrument` 插桩让其它模块在 raw syscall 层观察/改写。只插桩「现在有消费者」的号——全量插桩改写字节会破坏加固壳按 AOB 特征扫描（`expected 1 match, found 0`） | `Bcore/box-native/src/main/jni/syscall/syscall_hook.cpp`；`Bcore/box-native/src/main/jni/syscall/syscall_scan.cpp`；`Bcore/box-native/src/main/jni/syscall/logic.md`；`AGENTS_MEMORY.md` §4.5 |
| maps 视图隐藏 / fail-open / userfaultfd 锁序反转 | `hide/map_hider.cpp` / `box::Hide` | `hide` 只改「别人看到的 `/proc/self/maps` 视图」，只做行过滤**且这是编译期固定的唯一行为** —— 相邻 VMA 合并（`kHideMapsMerge`）与内存段换匿名页（`kHideMemoryReplace`）已连同 `hide_policy.{h,cpp}` / `memory_hider.{h,cpp}` 一起**永久删除**，不是「默认关」而是「不存在」。转换失败走 fail-open（原样交回原始字节，宁可漏隐藏不少字节）。读 maps 需 `mmap_read_lock`，而 ART GC 在持 `mmap_write_lock` 时处理 userfaultfd 缺页又会进本 hook，`classify_fd`/`lookup_stream` 因此刻意不取全局锁，否则锁序反转导致 uffd 超时 → SIGBUS | `Bcore/box-native/src/main/jni/hide/map_hider.cpp`；`Bcore/box-native/src/main/jni/hide/hide.h`；`AGENTS_MEMORY.md` §4.4 / §8（0.8.21+） |
| 镜像文件 (`crc_image` / `.artwork`) | 磁盘侧伪装 / `.art_cache_<pid>_<idx>.bin` | crc 模块为被索引模块（默认 `libc.so,libart.so`）生成「内容 = 当前活内存」的镜像文件，把对目标模块的只读打开重定向过去，让磁盘侧输出 P（与内存一致）；镜像落在 `<cache>/.artwork/` | `Bcore/box-native/src/main/jni/crc/crc_image.cpp`；`Bcore/box-native/src/main/jni/crc/crc_snapshot.cpp`；`Bcore/box-native/src/main/jni/crc/README.md`；`AGENTS_MEMORY.md` §4.6 |
| `ImageTable` 三缓冲 | `g_reader_count[3]` / `publish_table` / `TableRead` | crc 的区间表用三块不可变快照：写者挑一块「非活动且读者计数为 0」的缓冲写完再切换，抢不到就放弃本次发布，避免读写竞争 | `Bcore/box-native/src/main/jni/crc/crc_image.cpp` / `crc/crc.h`；`AGENTS_MEMORY.md` §8（0.8.9） |
| path redirect | `PathRedirect.java` / `redirect_map.cpp` | 访客路径 → 宿主内部路径的映射规则有**两份真源**：Java 侧 `PathRedirect.java` 与 native 侧 `io/redirect_map.cpp`（`map_guest_path` / `reverse_map_path`）；`DEVELOPER.md` 硬规则：改一边必须同步改另一边 | `Bcore/box-share/src/main/java/xin/micro/blackbox/PathRedirect.java`；`Bcore/box-native/src/main/jni/io/redirect_map.cpp`；`DEVELOPER.md` |

---

## 四、link 通道

| 术语 | 英文 / 别名 | 含义 | 首次出现 / 相关文件 |
|---|---|---|---|
| `AF_UNIX SOCK_SEQPACKET` / 抽象命名空间 | `\0blackbox.link.<uid>` | native link 的控制面：AF_UNIX 有序包 socket，抽象命名空间地址只由 `getuid()` 推导，**不需要环境变量**；`SOCK_CLOEXEC` 使 exec 子孙不继承 | `Bcore/box-native/src/main/jni/link/link_socket.cpp`；`docs/link.md`；`AGENTS_MEMORY.md` §4.7 |
| `SCM_RIGHTS` | fd 传递 | 用 Unix socket  ancillary data 把共享内存 fd 从一端传给另一端（binder 句柄不能这样传） | `Bcore/box-native/src/main/jni/link/link_socket.cpp` / `link_shm.cpp`；`docs/link.md` |
| `SO_PEERCRED` | 对端凭据 | 服务端用它拿到内核可信的 pid → `ClientResolver`（`BProcessManager.findProcessByPid`），拿不到再沿 ppid 链找已注册祖先；访客零 Java 代码也能定身份 | `Bcore/src/main/jni/link/link_service.cpp`；`AGENTS_MEMORY.md` §4.7 |
| `memfd_create` | 匿名内存文件 | link 数据面共享内存的 fd 来源：`syscall(__NR_memfd_create=279, MFD_CLOEXEC)`（libc 包装 API 30 才有，minSdk 23 只能走 syscall），失败退回 `/dev/ashmem` | `Bcore/box-native/src/main/jni/link/link_shm.cpp`；`AGENTS_MEMORY.md` §4.7 |
| 共享内存环 | SPSC ring / `kRegionCapacity=256*1024` | 每端一块 256KB 环形区（头 4KB，记录 = `u32 length` + 数据，可跨环尾两段拷），`__atomic_*` acquire/release 同步，不用 `PTHREAD_PROCESS_SHARED` 互斥量；载荷超过 `kInlineLimit=1024` 才走它，建不起来只退回内联 | `Bcore/box-native/src/main/jni/link/link_shm.cpp`；`docs/link.md`（数据面章节） |
| `vpid` / `parentVpid` | 虚拟进程 id / 父进程 id | 框架给虚拟进程编的 id（虚拟应用 `0..99`，子孙进程从 `CHILD_VPID_START=100` 起），`ProcessRecord`/`BProcessManager`/`BLinkManagerService` 用它标识进程；`parentVpid` 是这份记录的父进程 vpid，虚拟应用主进程为 `-1`。exec_env 只传一个 `BOX_VPID`（父进程的 vpid），service 据此为子进程现分配 vpid 并发 `ClientConfig` | `Bcore/box-native/src/main/jni/io/exec_env.cpp`；`Bcore/src/main/java/xin/micro/blackbox/server/ProcessRecord.java`；`Bcore/src/main/java/xin/micro/blackbox/server/link/BLinkManagerService.java` |
| `ClientConfig` / `RemoteConfig` | 客户端配置 / link 下发配置 | `ClientConfig` 是 `box-share` 的 Parcelable 实体（Java 侧）；`RemoteConfig` 是 `link/link.h` 里 `class box::Link` 的嵌套 POD 结构，由服务端 `ConfigResolver`（`BEnvironmentX` + `ProcessCore`）当场算、随注册回包下发；注册即隐含 keep alive，没有 unregister/pull-config 码 | `Bcore/box-share/src/main/java/xin/micro/blackbox/entity/ClientConfig.java`；`Bcore/box-native/src/main/jni/link/link.h`；`Bcore/src/main/jni/link/link_service.cpp`；`docs/link.md` |

---

## 五、插件

| 术语 | 英文 / 别名 | 含义 | 首次出现 / 相关文件 |
|---|---|---|---|
| 插件 ABI | `BlackBoxPlugin` / `PluginApi` / `PluginDescriptor` / `PluginEvent` / `PluginManager` / `PluginUiPage` / `PluginHost` | 七个类构成全部插件接口：入口接口（`onLoad(PluginApi)` + `onEvent(...)`）、API 门面（id / 目录 / 宿主 Context / 进程类型 / `registerUi`）、描述实体（三进程入口字段）、事件枚举、加载/启停/事件派发管理器、界面契约；`API_VERSION=2` 硬校验，只提供「加载 + 事件 + 界面注册」，无「读内存/下 hook」宿主 API | `Bcore/box-share/src/main/java/xin/micro/blackbox/share/plugins/` |
| `boxplugin.json` | 插件清单 | 插件 zip 内的描述文件，六个必填字段（`apiVersion`/`id`/`name`/`description`/`versionCode`/`dex`）+ 三个**可空**入口（`clientEntryClass`/`mainEntryClass`/`serviceEntryClass`，至少一个非空）；`id` 必须等于 zip 文件名 | `box-plugins/plugin-example/src/main/plugin/boxplugin.json`；`Bcore/box-share/src/main/java/xin/micro/blackbox/share/plugins/PluginManager.java`（`readDescriptor`） |
| `apiVersion` | 插件 API 版本 | `PluginManager` 硬校验：`!= 2` 直接拒绝加载（api2 = 加载 + 事件 + 界面注册）；api1 老插件（`mainClass` + `onLoad(File)`）必须按新字段重新打包 | `Bcore/box-share/src/main/java/xin/micro/blackbox/share/plugins/PluginManager.java`（`API_VERSION = 2`）；`plugins/*/src/main/plugin/boxplugin.json` |
| `clientEntryClass` / `mainEntryClass` / `serviceEntryClass` | 三进程入口类 | `boxplugin.json` 指定、由 `DexClassLoader.loadClass(descriptor.getEntryClass(processType))` 反射加载的类，须实现 `BlackBoxPlugin`。分别对应虚拟应用进程（`BAppClient`）、宿主主进程（`Main`）、服务进程（`Server`，`:black`）；都可空，宿主只实例化当前进程对应的那一个 | `box-plugins/plugin-example/src/main/plugin/boxplugin.json`；`Bcore/box-share/src/main/java/xin/micro/blackbox/share/plugins/PluginDescriptor.java` |
| `PluginApi` | 插件 API 门面 | 传给入口的唯一参数（实例，每插件每进程一份）：`getPluginId` / `getPluginDir` / `getPluginDataDir`（升级不清空的持久化目录）/ `getVirtualRoot` / `getHostContext` / `getProcessType` / `isMainProcess` / `registerUi` | `Bcore/box-share/src/main/java/xin/micro/blackbox/share/plugins/PluginApi.java` |
| `LSPlant` / `DexKit` | 插件自带 hook / dex 检索 | 主项目内**禁止**用 LSPlant（`DEVELOPER.md`），仅插件经 `compileOnly` 引 `:Bcore:lib-lsplant` 使用；`DexKit` 在插件里需显式 `System.loadLibrary("dexkit")`（`DexKitCompat` 封装），bridge 很贵要按需开、用完关 | `Bcore/lib-lsplant/`；`DEVELOPER.md`；`Bcore/box-share/src/main/java/xin/micro/blackbox/share/plugins/`；`AGENTS_MEMORY.md` §3.6 |

---

## 六、构建

| 术语 | 英文 / 别名 | 含义 | 首次出现 / 相关文件 |
|---|---|---|---|
| `compileOnly` | 仅编译期依赖 | 插件模块以 `compileOnly` 依赖 `:Bcore:box-client` / `:Bcore:box-native`：编译能见到类，运行期由宿主提供，**不打进插件 zip** | `box-plugins/gradle/plugin-common.gradle`；`box-plugins/plugin-*/build.gradle`；`AGENTS_MEMORY.md` §1 / §2.1 |
| PCH | precompiled header / `prefix.h` | native 构建提速：`Bcore/box-native/src/main/jni/prefix.h`（纯 libc/NDK/STL，不含项目头）与 `prefix_vmcore.h`，CMake `target_precompile_headers` + 必须命令行定义 `_GNU_SOURCE`（否则 clang 静默丢弃 PCH） | `Bcore/box-native/src/main/jni/prefix.h`；`Bcore/box-native/src/main/jni/CMakeLists.txt`；`AGENTS_MEMORY.md` §2.2 / §8（0.8.12-W） |
| prefab | AAR 里的 native 预构建包 | `bytehook` / `shadowhook` / `xz` / `lsplant` 等以 prefab AAR 提供 CMake 目标；两个 hook AAR 的 `prefab.json` 依赖都是空数组，`find_package` 必须各自显式写，且 `app/build.gradle` 的 `packagingOptions.jniLibs` 要 pickFirst `**/libbytehook.so` 与 `**/libshadowhook.so` | `Bcore/box-native/build.gradle`；`Bcore/box-native/src/main/jni/CMakeLists.txt`；`app/build.gradle`；`AGENTS_MEMORY.md` §4.2.1 |
| `consumerProguardFiles` | 库模块消费型规则 | 挂在 **5 个库模块**（`:Bcore` / `box-client` / `box-share` / `box-native` / `android-mirror`）上，把 `gradle/consumer-rules.pro` 打进各自 AAR；app release 再显式引用一次 | `gradle/consumer-rules.pro`；各模块 `build.gradle`；`AGENTS_MEMORY.md` §7 |
| R8 | Android 代码压缩/混淆 | 全项目**唯一**在 `:app` release 开 `minifyEnabled true`（debug 与其余模块全 false）；规则只有两份：`gradle/consumer-rules.pro`（框架）+ `app/proguard-rules.pro`（宿主 UI + `-dontwarn **`） | `app/build.gradle`；`gradle/consumer-rules.pro`；`app/proguard-rules.pro`；`AGENTS_MEMORY.md` §7 |

---

## 相关文件

- 目录导航：[README.md](./README.md)；目录地图：[01-directory-map.md](./01-directory-map.md)
- Java Hook 框架全貌：[20-java/03-hook-framework.md](../20-java/03-hook-framework.md)
- Native 子系统全貌：[30-native/README.md](../30-native/README.md)
- 插件体系：[40-plugins/README.md](../40-plugins/README.md)
- 完整设计文档：[`docs/link.md`](../../link.md)
- 全局导航：[docs/struct/README.md](../README.md)；知识库：[`AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md)
