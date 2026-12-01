# 07 / 共享层实体与工具（`box-share` Java 包）

> 讲 `Bcore/box-share/src/main/java/xin/micro/blackbox/` 下的 Java 代码：虚拟文件系统环境、
> 路径映射、AIDL 可序列化实体、服务端包/用户状态、进程模型常量与跨层工具。
> 这些类被 `:app` / `:black` / `:pN` **三个进程同时依赖**，配合
> `Bcore/box-share/src/main/aidl/` 的 26 个 AIDL 契约（见 [02-server.md](./02-server.md)）。

---

## 职责 / 定位

`box-share` 是**唯一不依赖 Android 组件、被三进程共用**的 Java 包。它提供：

1. **虚拟路径环境**：`BEnvironmentX`（所有虚拟路径的根）、`PathRedirect`（路径映射规则）；
2. **跨进程数据**：`entity/*`、`server/pm/*`、`server/user/*` —— 全部 `Parcelable` / AIDL 可序列化；
3. **进程模型**：`share/process/ProcessCore`、`share/model/ProcessType` / `ServicesNames`、
   `share/GlobalConfig` —— 三进程分流与服务名的唯一真源；
4. **工具与兼容层**：`utils/*`（反射、文件、native 调用、Provider 调用）与 `utils/compat/*`（各
   Android 版本的系统隐藏 API 包装）。

当前 `src/main/java` 下共 **50 个 `.java` 文件**。本文用表格把每个类映射到「职责 → 谁用它」。

---

## 关键内容

### 三个跨层关键点（重点）

#### ① `PathRedirect.java` —— 路径映射「唯一真源之一」

文件：`Bcore/box-share/src/main/java/xin/micro/blackbox/PathRedirect.java`（`final class:24`）

| 符号 | 行 | 职责 |
|---|---|---|
| `configure(int userId, ...)` | 76 | 写入配置（synchronized 串行化，读方用不可变 `Snapshot` + `AtomicReference` 发布） |
| `mapPath(String)` / `mapPath(String, Snapshot)` | 103 / 108 | 路径映射核心（不重定向：已在虚拟根之下 / 宿主私有目录 / 真实 APK） |
| `apply(String)` / `applyOrNull(String)` | 204 / 236 | 对路径做重定向，返回可直接用的路径（对应 native 的 `apply_redirect`） |
| `reverse(String)` / `reverseOrNull(String)` | 246 / 266 | 反向还原：虚拟路径 → 真实路径（对应 native 的 `reverse_redirect`） |
| `isVirtualPath(String)` | 271 | 判某路径是否已在虚拟根之下 |
| `mapPaths(String[])` | 289 | 批量版本，整批只读一次快照 |

> **DEVELOPER.md 硬规则**：`Bcore/box-share/src/main/java/xin/micro/blackbox/PathRedirect.java`
> 是 `Bcore/box-native/src/main/jni/io/redirect.cpp` 的 Java 实现，**对这两个文件的逻辑改动必须同步**。
> 类注释明写「纯 Java 版的路径重定向（迁移自 native `box::Io`）」「与原 native 实现的语义保持一致」；
> 语义要点：`/data/user/<uid>/...`、`/data/user_de/<uid>/...` 保留调用者指定 uid；`/data/data/...`
> 映射到当前虚拟 uid；外部存储别名（`/sdcard` 等）归一到 `ex_v/storage/emulated/<uid>`。
> Java 侧无法在 vfork 子进程等极端环境下保证与 native 相同的「无锁无分配」，但快照读是原子的。
> Native 侧详见 [30-native/03-io-redirect.md](../30-native/03-io-redirect.md)。

#### ② `ProcessCore` —— 进程类型判定的唯一真源

文件：`Bcore/box-share/src/main/java/xin/micro/blackbox/share/process/ProcessCore.java`（`class:13`）

| 符号 | 行 | 职责 |
|---|---|---|
| `INSTANCE` | 14 | 饿汉单例 |
| `init(Context)` | 23 | 取进程名 → 对宿主包名判：`== 宿主包名 → Main`；`endsWith(服务名) → Server`；否则 `BAppClient` |
| `getInstance()` | 37 | 取单例 |
| `getHostPackageName()` | 61 | 宿主包名 |
| `isVirtualProcess()` / `isMainProcess()` / `isServerProcess()` | 65 / 69 / 73 | 三类判据 |
| `getProcessType()` | 77 | 返回 `ProcessType` |

`ProcessType`（`Bcore/box-share/src/main/java/xin/micro/blackbox/share/model/ProcessType.java:6`，
`enum`）三值 `Server` / `BAppClient` / `Main`。**整个框架的分流都靠它**：
`BlackBoxCore.doAttachBaseContext()`（[01-core-entry.md](./01-core-entry.md)）、
`HookManager.init()`、`MethodHook.isEnable()`、`BinderMethodHook.isEnable()` 都读同一个
`isVirtualProcess()`，保证「宿主 / 服务端不装、不启用访客 Hook」。

#### ③ `ProviderCall` —— 跨进程 ContentProvider 调用的唯一通道

文件：`Bcore/box-share/src/main/java/xin/micro/blackbox/utils/provider/ProviderCall.java`（`class:21`）

| 符号 | 行 | 职责 |
|---|---|---|
| `callSafely(String authority, String methodName, String arg, Bundle bundle)` | 22 | 吞异常的 `call`（`Log.e("[ProviderCall]", "callSafely failed: ...")`:26），失败返回 null |
| `call(String authority, Context, String method, String arg, Bundle bundle, int retryCount)` | 31 | 走 `ContentProviderCompat.call(context, uri, method, arg, bundle, retryCount)`:33 |
| `Builder.retry(int)` / 默认 `retryCount = 5` | 85 / 45 | 默认 **5 次重试**，每次重新 acquire provider |

两个使用方向：
- `:app / :pN → :black`：`ServicesMain.getService()` 用 `ProviderCall.callSafely(
  StubManifest.getBindProvider(), "VM", ..., bundle)` 取服务 binder（见 [02-server.md](./02-server.md)）；
- `:black → :pN`：`BProcessManager.initProcessL()` 用
  `ProviderCall.callSafely(record.getProviderAuthority(), "_VM_|_init_process_", null, bundle)`:170
  反向拉起并 attach 访客进程（唯一入口，见 [05-stub-components.md](./05-stub-components.md)）。

重试不仅是容错：每次重新 acquire provider 会把 `:black` 重新算进可感知 oom_adj，顺带解冻
Cached Apps Freezer（见 [02-server.md](./02-server.md) 的守护说明）。

---

### `BEnvironmentX` —— 虚拟文件系统根

文件：`Bcore/box-share/src/main/java/xin/micro/blackbox/BEnvironmentX.java`（`class:47`）

| 符号 | 行 | 职责 |
|---|---|---|
| `JUNIT_JAR` | 78 | `new File(PrivateRoot.Cache.getDir(), "junit.apk")` —— `BlackBoxCore.initJarEnv()` 释出的 assets 目标 |
| `SystemLibrary.getDir()` / `.apk` | 87 / 93 | `<system>/lib` 下的 fake 系统库 |
| `PrivateRoot`（`class:137`） | 137 | 虚拟系统根：`/virtual/system`，含 `user.conf`（`:144`）、`uid.conf`（`:148`）、`fake_location.conf`（`:156`） |
| `PrivateRoot.Cache`（`class:160`，`getDir():161`） | 160 / 161 | 缓存根：`/virtual/cache` —— **插件运行期 zip 与解压目录都在这里** |
| `UserSpace` / `PackageCache` 等内部类 | 197 / 257 起 | 按 userId / packageName 细分的数据目录 |

谁用它：`PluginManager`（插件 zip 与解压目录都在 `<cache>/plugins`、`<cache>/<id>`，私有数据在
`<cache>/plugin-data/<id>`，由 `ProcessCore.init()` 触发加载）、`ClientConfig`（进程配置里的路径）、
`BlackBoxCore.initJarEnv():322`、几乎所有 IO 相关代码。
路径映射规则本身在 `PathRedirect`，`BEnvironmentX` 只负责「根」的命名。

---

### 文件/类 → 职责 → 谁用它（完整表格）

#### `entity/*`（AIDL 可序列化实体，配合 `box-share/src/main/aidl/`）

| 类 | 职责 | 谁用它 |
|---|---|---|
| `entity/ClientConfig.java` | 进程配置（下行 `_VM_|_client_config_`）：包名、进程名、vpid、parentVpid、vuid、userId | `StubContentProvider.call` → `BClient.initProcess`、插件 `ON_CLIENT_INIT` |
| `entity/JobRecord.java` | Job 调度记录 | `BJobManager` / `ClientJobServiceManager` |
| `entity/UnbindRecord.java` | unbindService 记录 | `ClientServiceManager` |
| `entity/am/PendingResultData.java` | 广播 pending result | `StubBroadcastReceiver` → 虚拟 AMS |
| `entity/am/ReceiverData.java` | 广播接收数据 | `BroadcastManager` |
| `entity/am/RunningAppProcessInfo.java` | 运行进程信息 | `BActivityManagerService.getRunningAppProcesses` |
| `entity/am/RunningServiceInfo.java` | 运行服务信息 | `ActiveServices` / `BActivityManager` |
| `entity/location/BCell.java` | 虚拟基站 | `BLocationManagerService` |
| `entity/location/BLocation.java` / `BLocationConfig.java` | 虚拟定位与配置 | `BLocationManagerService`（`fake_location.conf`） |
| `entity/pm/InstalledPackage.java` | 已安装包信息 | `BPackageManagerService` |
| `entity/pm/InstallOption.java` | 安装选项（`installBySystem` / `installByStorage`） | `BlackBoxCore.installPackageAsUser` |
| `entity/pm/InstallResult.java` | 安装结果 | `BPackageManager` |

#### `server/pm/*` —— 包安装状态（服务端存储）

| 类 | 职责 | 谁用它 |
|---|---|---|
| `server/pm/BPackage.java` | 解析后的访客包信息（Activity/Service/Provider/权限清单） | `BPackageManagerService` / `BPackageParser` |
| `server/pm/BPackageSettings.java` | 每个包的安装设置（也作为 AIDL `Parcelable`） | `BPackageManagerService` 的 settings 持久化 |
| `server/pm/BPackageUserState.java` | 某用户对某包的状态（安装/卸载/隐藏） | `BPackageManagerService` 按 userId 查询 |

#### `server/user/*` —— 多用户

| 类 | 职责 | 谁用它 |
|---|---|---|
| `server/user/BUserHandle.java` | uid/userId 换算；`getUserId(int uid):208`（`UserHandle.getUserId` 是 @hide，**一律用这个**） | 全部 userId 相关代码；`MethodParameterUtils.replaceBroadcastUserId` |
| `server/user/BUserInfo.java` | 用户信息（AIDL `BUserInfo.aidl` 的 Java 实现） | `BUserManagerService` / `BlackBoxCore.getUsers()` |
| `server/user/BUserStatus.java` | 用户状态（创建/删除/运行中） | `BUserManagerService` |

#### `share/*` —— 进程模型与全局常量

| 类 | 职责 | 谁用它 |
|---|---|---|
| `share/GlobalConfig.java`（`class:3`） | 全局开关/常量 | 各模块读取 |
| `share/model/ProcessType.java`（`enum:6`） | `Server / BAppClient / Main` | `ProcessCore` / `BlackBoxCore` |
| `share/model/ServicesNames.java`（`class:3`） | 10 个服务名常量（实际注册 8 个，见 [02-server.md](./02-server.md)） | `ServiceManager` / `BxxxManager` / `BindProvider` |
| `share/process/ProcessCore.java`（`class:13`） | 进程类型判定（见上方②） | 全部进程 |

#### `utils/*` —— 工具与兼容层

| 类 | 职责 | 谁用它 |
|---|---|---|
| `utils/Reflector.java` | 反射封装（mirror 体系的基础） | 所有 `XxxStub` / `compat/*` |
| `utils/FileUtils.java` | 文件/目录工具，`chmod`（`FileMode.MODE_IRUSR` 等） | `PluginManager`（dex/so 只读）、`BlackBoxCore.initJarEnv()` |
| `utils/NativeUtils.java` | 加载 native 库 / 调 JNI 的封装 | `VMCore` / 各 native 入口 |
| `utils/provider/ProviderCall.java`（`class:21`） | 跨进程 Provider 调用（见上方③） | `ServicesMain` / `BProcessManager` |
| `utils/AbiUtils` / `ArrayUtils` / `CloseUtils` / `ComponentUtils` / `Md5Utils` / `ProcessUtils` / `ShellUtils` / `Slog` / `SystemLibraryCompat` | ABI、数组、关闭流、ComponentName、MD5、进程、shell、日志、系统库等小工具 | 分散在各模块 |
| `utils/compat/*`（13 个） | 按 Android 版本包装隐藏 API：`AccountManagerCompat` / `ActivityManagerCompat` / `ApplicationThreadCompat` / `BuildCompat` / `BundleCompat` / `ContentProviderCompat` / `ObjectsCompat` / `PackageParserCompat` / `ParceledListSliceCompat`（`getList(Object)` 见 [04-hook-proxies.md](./04-hook-proxies.md) §3.5）/ `StartActivityCompat` / `StrictModeCompat` / `SystemPropertiesCompat` | `proxies/*` 各 Stub、服务端 `BxxxManagerService` |

---

## 硬约束 / 陷阱

- **`PathRedirect.java` 与 `io/redirect.cpp` 逻辑改动必须同步**（`DEVELOPER.md` 明文）。Java 版是
  native `box::Io`（`io/io.h`）的迁移实现，语义不一致会造成「Java 层看到的路径」与「native 重定向后的路径」
  分裂，访客文件访问直接错乱。
- **`UserHandle.getUserId(int)` 是 @hide，android.jar 里没有**：取 userId 一律
  `BUserHandle.getUserId(Process.myUid())`（`BUserHandle.java:208`），编译坑见
  [04-hook-proxies.md](./04-hook-proxies.md) §3.5。
- **进程判定只有一个真源**：不要自己比对进程名字符串，统一 `ProcessCore.isVirtualProcess()` /
  `isMainProcess()` / `isServerProcess()`；Hook 的 `MethodHook.isEnable()` 也依赖它。
- **`ProviderCall.callSafely` 默认 5 次重试**：不要把它当「一次同步调用」用，失败返回 null 要判空；
  `ServicesMain` 收到 `DeadObjectException` 才 `invalidate()` 重取。
- **`ServicesNames` 10 个常量 ≠ 全部可用**：`ACCOUNT_MANAGER` / `V_SERVICE` 未注册进
  `ServiceManager` 表（见 [02-server.md](./02-server.md)）。
- `box-share` 不依赖 Android 四大组件，新增类要保持可序列化 / 无 Context 强耦合，否则 `:black`
  与 `:pN` 会加载失败。

---

## 相关文件

- 共享层模块与 AIDL：[10-modules/box-share.md](../10-modules/box-share.md)
- 跨层硬约束汇总：[50-guides/02-hard-rules.md](../50-guides/02-hard-rules.md)
- Native IO 重定向：[30-native/03-io-redirect.md](../30-native/03-io-redirect.md)、[DEVELOPER.md](../../../DEVELOPER.md)
- 同目录：[01-core-entry.md](./01-core-entry.md)（`ProcessCore`）、[02-server.md](./02-server.md)（`ServicesNames` / `ProviderCall` / AIDL）、[04-hook-proxies.md](./04-hook-proxies.md)（`BUserHandle` / `ParceledListSliceCompat`）、[06-plugin-system.md](./06-plugin-system.md)（`BEnvironmentX.PrivateRoot.Cache`）
