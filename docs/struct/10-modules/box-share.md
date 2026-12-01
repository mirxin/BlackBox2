# :Bcore:box-share — 共享层

> `com.android.library` 模块，`namespace xin.micro.blackbox.share`，`src/main/` 共 79 个文件。
> 它是**服务端与访客端共享的契约层**：AIDL 接口、跨进程 Parcelable 实体、路径映射、
> 进程/服务名常量、通用工具。依赖 `:Bcore:android-mirror`（唯一项目内依赖），被
> `:Bcore`、`:Bcore:box-client`、`:app` 依赖。

配置来源：[`../../../Bcore/box-share/build.gradle`](../../../Bcore/box-share/build.gradle)。

---

## 职责 / 定位

- 定义 Binder 服务接口（`src/main/aidl/.../server/*.aidl`）与共享 Parcelable 实体
  （`entity/*`、`server/pm/*`、`server/user/*`），让 `:black` 服务端与访客进程用同一套 IPC 契约。
- 提供路径环境 `BEnvironmentX` 与**纯 Java 路径重定向** `PathRedirect`。
- 提供进程类型 `ProcessType`、服务注册名 `ServicesNames`、进程判定 `ProcessCore` 等常量/状态。
- 提供 `utils/`（反射、文件、Native 加载、ProviderCall、兼容层）供全框架复用。

### build.gradle 关键开关

| 配置项 | 值 | 说明 |
|---|---|---|
| `namespace` | `xin.micro.blackbox.share` | — |
| `aidl` | `true` | 26 个 `.aidl`（`src/main/aidl/` 下共 27 个文件，含 1 个 `readme.md`） |
| `buildConfig` | `false` | 全仓无 `BuildConfig` 引用 |
| `prefab` | `true` | 与 native 路径映射协同 |
| 依赖 | `project(':Bcore:android-mirror')` + `androidx.appcompat:appcompat:1.7.0` | 仅一个项目内依赖 |

---

## 关键内容

### AIDL 契约（根目录 `Bcore/box-share/src/main/aidl/xin/micro/blackbox/`）

共 26 个 `.aidl`：

| 子目录 / 文件 | 职责 |
|---|---|
| `client/IBClient.aidl` | 访客客户端回调接口 |
| `entity/ClientConfig.aidl`、`JobRecord.aidl`、`UnbindRecord.aidl` | 顶层共享实体 |
| `entity/am/PendingResultData.aidl`、`ReceiverData.aidl`、`RunningAppProcessInfo.aidl`、`RunningServiceInfo.aidl` | ActivityManager 相关 Parcelable |
| `entity/location/BCell.aidl`、`BLocation.aidl` | 定位相关 Parcelable |
| `entity/pm/InstalledPackage.aidl`、`InstallOption.aidl`、`InstallResult.aidl` | 包安装相关 Parcelable |
| `server/IEmpty.aidl`、`ILinkManager.aidl` | 通用占位接口 + native link 的 Binder 控制接口 |
| `server/am/IBActivityManagerService.aidl`、`IBJobManagerService.aidl` | AM / Job 服务接口 |
| `server/accounts/IBAccountManagerService.aidl`、`server/location/IBLocationManagerService.aidl`、`server/notification/IBNotificationManagerService.aidl`、`server/os/IBStorageManagerService.aidl`、`server/pm/IBPackageManagerService.aidl`、`IBPackageInstallerService.aidl`、`BPackageSettings.aidl`、`server/user/IBUserManagerService.aidl`、`BUserInfo.aidl` | 各系统服务 Binder 接口与共享实体 |

> AIDL 的 Java 实现（同名 `.java` 的 Parcelable 类）在 `src/main/java/xin/micro/blackbox/entity/`、
> `server/pm/`、`server/user/` 下，与 `.aidl` 一一对应。

### Java 包职责表（根目录 `Bcore/box-share/src/main/java/xin/micro/blackbox/`）

| 子包 / 文件 | 职责 |
|---|---|
| `BEnvironmentX.java` | 路径环境：虚拟根目录、私有目录、缓存目录（`PrivateRoot.Cache.getDir()` 是插件 zip / 解压目录 / 插件数据目录的根，由 `ProcessCore.init()` 触发加载）等常量 |
| `PathRedirect.java` | **纯 Java 路径重定向**（迁移自 native `box::Io`，`io/io.h`）：`/data/user/<uid>/...` 保留 uid、`/data/data/...` 映射到虚拟 uid、外部存储别名归一到 `ex_v/storage/emulated/<uid>`；快照读 + `AtomicReference` 发布 |
| `entity/*`（`ClientConfig`、`JobRecord`、`UnbindRecord`、`am/*`、`location/*`、`pm/*`） | AIDL Parcelable 的 Java 实现 + `BLocationConfig` 等辅助 |
| `server/pm/BPackage.java`、`BPackageSettings.java`、`BPackageUserState.java` | 虚拟包信息 / 安装设置 / 用户状态（服务端与客户端共享的持久模型） |
| `server/user/BUserHandle.java`、`BUserInfo.java`、`BUserStatus.java` | 虚拟用户句柄 / 信息 / 状态；取 user id 一律走 `BUserHandle.getUserId(Process.myUid())` |
| `share/GlobalConfig.java` | 全局开关 |
| `share/model/ProcessType.java` | **关键枚举**（见下） |
| `share/model/ServicesNames.java` | **关键常量类**（见下） |
| `share/process/ProcessCore.java` | 进程类型判定：`init()` 按进程名区分 `Main` / `Server` / `BAppClient`，`getInstance()` 全框架共用 |
| `utils/Reflector.java` | 反射封装（配合 `android-mirror`） |
| `utils/FileUtils.java`、`NativeUtils.java`、`provider/ProviderCall.java` | 文件 / Native 库加载 / 跨进程 ContentProvider 调用（最坏重试 5 次，见 `LinkProcessActivity` 注释） |
| `utils/compat/*`（`BuildCompat`、`ActivityManagerCompat`、`PackageParserCompat`、`StartActivityCompat`、`BundleCompat`、`AccountManagerCompat`、`SystemPropertiesCompat`、`StrictModeCompat`、`ParceledListSliceCompat`、`ObjectsCompat`、`ContentProviderCompat`、`ApplicationThreadCompat`） | 按 AOSP 版本适配隐藏 API 的静态工具 |
| `utils/AbiUtils.java`、`ArrayUtils.java`、`CloseUtils.java`、`ComponentUtils.java`、`Md5Utils.java`、`ProcessUtils.java`、`ShellUtils.java`、`Slog.java`、`SystemLibraryCompat.java` | 通用工具 |

### 两个关键类：`ProcessType` 与 `ServicesNames`

- **`Bcore/box-share/src/main/java/xin/micro/blackbox/share/model/ProcessType.java:6`** —
  `public enum ProcessType { Server, BAppClient, Main }`：
  `Server` = `:black` 服务进程、`BAppClient` = 访客虚拟应用进程 `:p0..:p99`、
  `Main` = 宿主主进程。`ProcessCore.init()`（同模块 `share/process/ProcessCore.java:23`）
  据此给当前进程分类，`BlackBoxCore`、各 manager 都按它决定初始化路径。
- **`Bcore/box-share/src/main/java/xin/micro/blackbox/share/model/ServicesNames.java:3`** —
  `public class ServicesNames`，全是 `static final String` 服务注册名（包声明为
  `xin.micro.blackbox.share`）：

  | 常量 | 值 |
  |---|---|
  | `ACTIVITY_MANAGER` | `"activity_manager"` |
  | `JOB_MANAGER` | `"job_manager"` |
  | `PACKAGE_MANAGER` | `"package_manager"` |
  | `STORAGE_MANAGER` | `"storage_manager"` |
  | `USER_MANAGER` | `"user_manager"` |
  | `V_SERVICE` | `"v_service"` |
  | `NOTIFICATION_MANAGER` | `"notification_manager"` |
  | `ACCOUNT_MANAGER` | `"account_manager"` |
  | `LOCATION_MANAGER` | `"location_manager"` |
  | `LINK_MANAGER` | `"link_manager"` |

  `LINK_MANAGER` 的注释指明它是「native link 注册表的只读/控制入口（见 `ILinkManager.aidl`），
  注册表本身在 `:black` 的 native 里，app 主进程只能通过这个 Binder 服务访问」——
  对应 `Bcore` 的 `BLinkManagerService`。

---

## 硬约束 / 陷阱

- **`PathRedirect.java` 与 `Bcore/box-native/src/main/jni/io/redirect.cpp` 一一对应，逻辑改动必须同步**
  ——这是 [`../../../DEVELOPER.md`](../../../DEVELOPER.md) 的硬规则：
  `PathRedirect.java` 是 native `io/redirect.cpp`（及 `redirect_map.cpp` 的
  `map_guest_path` / `path_is_virtual_under` / `reverse_map_path`）的 Java 实现。
  改虚拟根、别名列表、uid 映射任何一处，Java 与 C++ 两侧必须一起改，否则访客进程里
  Java 层与 Native 层对同一路径的重定向结果不一致。详见
  [50-guides/02-hard-rules.md](../50-guides/02-hard-rules.md)。
- `ProcessCore` 注释「底层文件 不应依赖其他文件」——不要在它里面引上层模块。
- 本模块 `aidl = true`：新增 Binder 接口 / Parcelable 要同时补 `.aidl` 与对应 `.java` 实现。

---

## 延伸阅读

- 硬规则（含 `PathRedirect`）：[50-guides/02-hard-rules.md](../50-guides/02-hard-rules.md)
- 共享层专题：[20-java/07-share-layer.md](../20-java/07-share-layer.md)
- 路径重定向 native 侧：[box-native.md](./box-native.md)、[30-native/01-overview.md](../30-native/01-overview.md)
- Native link 完整设计：[`../../link.md`](../../link.md)
- 知识库：[`../../../AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md) §1 / §3 / §4
