# :Bcore — 框架门面 + 服务端模块

> `:Bcore` 是 `com.android.library` 模块，`namespace xin.micro.blackbox`。它承载两件事：
> ① 对外门面 `BlackBoxCore`（宿主 App 唯一直接调用的入口）；② 服务端进程 `:black` 里
> 各系统服务的**服务端实现**（`server/` 下的 `BxxxManagerService`）。同时它也是
> **框架组件注册中心**——所有 Stub 组件都声明在它的 `AndroidManifest.xml`。

配置来源：[`../../../Bcore/build.gradle`](../../../Bcore/build.gradle)。

---

## 职责 / 定位

| 区域 | 职责 |
|---|---|
| `BlackBoxCore.java` | 框架门面：初始化 `HiddenApiBypass`、`ProcessCore`、启动服务端与访客环境 |
| `server/`（48 个 Java） | `:black` 进程里各虚拟系统服务的实现（AM / PM / Job / User / Account / Location / Notification / Storage / Link） |
| `src/main/AndroidManifest.xml` | 框架组件注册中心：`BindProvider`、`DaemonService`、`Stub*` 百族组件 |
| `src/main/jni/` | native link **服务端侧**，产物 `libbmlink.so`（`:black` 进程加载） |

### build.gradle 关键开关

| 配置项 | 值 | 说明 |
|---|---|---|
| `namespace` | `xin.micro.blackbox` | — |
| `aidl` | `false` | 本模块没有 `.aidl`（AIDL 在 `android-mirror` / `box-share`） |
| `buildConfig` | `false` | 全仓无 `BuildConfig` 引用 |
| `prefab` | `true` | 暴露 native 链接信息 |
| `externalNativeBuild` | `src/main/jni/CMakeLists.txt` | 产出 `libbmlink.so`（见下） |
| `hiddenapibypass` | `6.2` | `org.lsposed.hiddenapibypass:hiddenapibypass:6.2` |

依赖（`Bcore/build.gradle:65-81`）：`project(':Bcore:android-mirror')`、`project(':Bcore:box-share')`、
`project(':Bcore:box-client')`、`project(':Bcore:box-native')`，加
`androidx.appcompat` / `androidx.core` 与 `hiddenapibypass:6.2`。
> `:Bcore` 显式依赖 `:Bcore:box-native` 不是为了 Java 类：native link 服务端 CMake 要引用
> `box-native` 的共用 `link/` 源码路径，而 `box-client` 对它是 `implementation`（不传递），
> 故在此显式声明。

---

## 关键内容

### Java 结构（根目录 `Bcore/src/main/java/xin/micro/blackbox/`）

| 子包 / 文件 | 职责 |
|---|---|
| `BlackBoxCore.java` | 框架入口：`doAttachBaseContext()` 里 `HiddenApiBypass.addHiddenApiExemptions("")`（SDK≥P），`doCreate()` 由 `App.java` 调用 |
| `server/BlackBoxSystem.java`、`server/ISystemService.java`、`server/ServiceManager.java`、`server/ProcessRecord.java`、`server/BProcessManager.java` | 服务端框架骨架、服务注册、进程记录 |
| `server/BindProvider.java` | `ContentProvider`，框架组件注册中心里最关键的 Binder 入口（authorities 见 Manifest） |
| `server/DaemonService.java`、`server/DaemonService$DaemonInnerService` | `:black` 前台服务（保活 / 拉起） |
| `server/am/BActivityManagerService.java`、`ActivityStack.java`、`ActivityRecord.java`、`TaskRecord.java`、`ActiveServices.java`、`BroadcastManager.java`、`PendingIntentRecord.java`、`UserSpace.java`、`BJobManagerService.java` | Activity / Service / 广播 / Job / Task 的服务端实现 |
| `server/pm/BPackageManagerService.java`、`BPackageInstallerService.java`、`ComponentResolver.java`、`IntentResolver.java`、`Settings.java`、`PackageMonitor.java`、`PackageManagerCompat.java`、`SplitApkCompat.java`、`installer/*Executor.java` | 包管理、安装/卸载/多用户、组件解析 |
| `server/user/BUserManagerService.java` | 虚拟用户管理 |
| `server/accounts/BAccountManagerService.java`、`BAccount.java`、`BUserAccounts.java`、`TokenCache.java`、`RegisteredServicesParser.java` | 账户系统服务端 |
| `server/location/BLocationManagerService.java`、`server/notification/BNotificationManagerService.java` + `NotificationChannelManager/NotificationRecord`、`server/os/BStorageManagerService.java` | 定位 / 通知 / 存储服务 |
| `server/BLinkManagerService.java`、`LinkManager.java`、`LinkNative.java`、`GuestExitReport.java` | native link 的 Java 侧：`LinkNative` `System.loadLibrary("bmlink")`，`BLinkManagerService` 实现 AIDL `ILinkManager`（注册名 `ServicesNames.LINK_MANAGER = "link_manager"`） |
| `server/ParcelFileUtils.java`、`server/am/*` 等 | 跨进程 Parcel / fd 工具 |

### Native（根目录 `Bcore/src/main/jni/`）

| 文件 | 职责 |
|---|---|
| `CMakeLists.txt` | `project("blackbox-link")`，`add_library(bmlink SHARED ...)` → `libbmlink.so` |
| `bmlink.cpp` | JNI 入口（native 方法全 `n` 前缀）+ 两个 `@Keep` 回调 `resolveClient(int)` / `resolveConfig(int,int,String)` 供 JNI 反调 |
| `link/link_service.cpp/.h` | 服务端注册表 + 下发 + 反向调用 |
| `link/link_ancestry.cpp/.h` | 沿 `/proc/<pid>/stat` 的 ppid 链给 native 子进程归属虚拟应用（唯一调用方是 `link_service.cpp` 的 `resolve_client`） |

> **硬约定（见 [`../../../AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md) §5-14 / §8 0.8.21+）**：
> native link 的 **service 侧必须留在 `Bcore/src/main/jni/link/`**，只编进宿主 `libbmlink.so`；
> 两端共用的协议/传输/数据面源码与访客侧客户端在 `Bcore/box-native/src/main/jni/link/`
> （见 [box-native.md](./box-native.md)）。`Bcore/src/main/jni/CMakeLists.txt` 通过
> `${BOX_NATIVE_JNI_DIR}` 引用 box-native 的 `link_registry.cpp` / `link_socket.cpp` /
> `link_shm.cpp`；`bmlink` 与 `vmpreload` 编了同名符号，故 `bmlink` 加
> `-Wl,-Bsymbolic` 防止同进程符号串味。

### AndroidManifest —— 框架组件注册中心

来源：[`../../../Bcore/src/main/AndroidManifest.xml`](../../../Bcore/src/main/AndroidManifest.xml)（共 2632 行）。

| 区域 / 组件 | 行号 | 说明 |
|---|---|---|
| `BindProvider` | 370-373 | `android:name="xin.micro.blackbox.server.BindProvider"`，`authorities="${applicationId}.blackbox.BindProvider"`，`process=":black"` |
| `FileProvider` | 387-395 | `${applicationId}.blackbox.FileProvider`，`grantUriPermissions=true` |
| `StubBroadcastReceiver` | 375-383 | **1 个**，`xin.micro.blackbox.client.stub.StubBroadcastReceiver`，`process=":black"`，`<action ${applicationId}.stub_receiver>` |
| `DaemonService` | 397-405 | `:black`，`foregroundServiceType="specialUse"` |
| `DaemonService$DaemonInnerService` | 407-415 | `:black`，同上 |
| `#region StubActivity` | **417-1119** | 100 个（`P0..P99`），`process=":p0"..":p99"` |
| `#region StubService` | **1121-1523** | 100 个（`P0..P99`），`:p0..:p99` |
| `#region StubContentProvider` | **1525-2027** | 100 个（`StubContentProviderP0..P99`），`authorities="${applicationId}.stub_content_provider_N"` |
| `#region StubJobService` | **2029-2630** | 100 个（`P0..P99`），`:p0..:p99` |

> `:black` 来自 `Bcore/src/main/res/values/strings.xml:3` 的
> `<string name="black_box_service_name">:black</string>`。
> 每族 100 个（`StubManifest.FREE_COUNT = 100`，见
> `Bcore/box-client/src/main/java/xin/micro/blackbox/client/StubManifest.java:21`），
> 对应访客进程 `:p0..:p99`。

> **关键机制**：stub 组件**类**定义在
> `Bcore/box-client/src/main/java/xin/micro/blackbox/client/stub/`（`StubActivity` /
> `StubService` / `StubContentProvider` / `StubJobService` / `StubBroadcastReceiver`），
> 但**声明在 `:Bcore` 的 manifest** 里——库模块的 manifest 会合并进宿主 `:app` 的最终清单，
> 于是这 401 个组件都注册进宿主 APK。详见
> [20-java/05-stub-components.md](../20-java/05-stub-components.md)。

---

## 硬约束 / 陷阱

- Stub 组件类（`box-client/.../client/stub/`）与其 manifest 声明（`:Bcore`）分处两模块，
  改类名/包名必须同步 `Bcore/src/main/AndroidManifest.xml` 的 `android:name`。
- service 侧 native link 源码不得移回 `box-native`（见上「硬约定」）。
- `:Bcore` 是 library，自身 `minifyEnabled false`；混淆只发生在 `:app:release`。

---

## 延伸阅读

- 框架入口：[20-java/01-core-entry.md](../20-java/01-core-entry.md)
- 服务端实现：[20-java/02-server.md](../20-java/02-server.md)
- Stub 组件：[20-java/05-stub-components.md](../20-java/05-stub-components.md)
- Native link 通道：[30-native/07-link-channel.md](../30-native/07-link-channel.md)（完整版 [`../../link.md`](../../link.md)）
- 模块依赖分层：[`../../../Bcore/module.md`](../../../Bcore/module.md)
- 知识库：[`../../../AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md) §4.7 / §5-14 / §8
