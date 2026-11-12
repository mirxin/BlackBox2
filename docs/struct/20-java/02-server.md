# 02 / 服务端（:black 进程）

> 讲 `ProcessType.Server` 进程里的 Java 代码：所有 `BxxxManagerService` 实现、`Services`
> 注册、AIDL 接口、以及 `:black` 反向拉起 `:pN` 访客进程的链路。
> 实现主体在 `Bcore/src/main/java/xin/micro/blackbox/server/`，AIDL 契约在
> `Bcore/box-share/src/main/aidl/`。

---

## 职责 / 定位

`:black` 是 BlackBox 的**虚拟系统服务进程**。它持有：

- 全部 `BxxxManagerService`（虚拟 AMS / PMS / Job / Notification / User / Storage / Location / Link）；
- `ServiceManager` 里的服务表（进程内 Binder 单例）；
- `BindProvider`（对外按名字发服务 binder 的 ContentProvider）；
- `BProcessManager`（决定哪个访客跑在哪个 `:pN`，并发起进程 attach）；
- `DaemonService`（前台保活，避免 Android 11+ Cached Apps Freezer 冻结）；
- native link 注册表（`libbmlink.so` / `link_service.cpp`）的唯一 Java 入口。

`client/managers/` 侧的 `BxxxManager` 只是 Binder 客户端包装，二者**通过 AIDL 生成的
`IBxxxService.Stub/Proxy` 跨进程通信**。完整链路见 [50-guides/01-launch-flow.md](../50-guides/01-launch-flow.md)。

---

## 关键内容

### `ServicesNames` 常量表 vs `ServiceManager` 实际注册

文件：`Bcore/box-share/src/main/java/xin/micro/blackbox/share/model/ServicesNames.java`（`class:3`）
—— 包名是 `xin.micro.blackbox.share`，类名 `ServicesNames`（注意 `BlackBoxCore.java:41` 的 import 写作
`xin.micro.blackbox.share.ServicesNames`，与文件一致）。共 **10 个常量**：

| 常量 | 值 | 是否注册进 `ServiceManager` 表 | 服务端类 |
|---|---|---|---|
| `ACTIVITY_MANAGER` | `"activity_manager"` | 是 | `BActivityManagerService` |
| `JOB_MANAGER` | `"job_manager"` | 是 | `BJobManagerService` |
| `PACKAGE_MANAGER` | `"package_manager"` | 是 | `BPackageManagerService` |
| `STORAGE_MANAGER` | `"storage_manager"` | 是 | `BStorageManagerService` |
| `USER_MANAGER` | `"user_manager"` | 是 | `BUserManagerService` |
| `V_SERVICE` | `"v_service"` | **否** | —— |
| `NOTIFICATION_MANAGER` | `"notification_manager"` | 是 | `BNotificationManagerService` |
| `ACCOUNT_MANAGER` | `"account_manager"` | **否** | 类 `BAccountManagerService` 存在但未进表 |
| `LOCATION_MANAGER` | `"location_manager"` | 是 | `BLocationManagerService` |
| `LINK_MANAGER` | `"link_manager"` | 是 | `BLinkManagerService` |

文件：`Bcore/src/main/java/xin/micro/blackbox/server/ServiceManager.java`（`class:26`）

- 单例 `serviceManager` 双重检查锁（`get():34-46`）。
- 构造器 `ServiceManager():52-64` 一次性 `caches.put(...)` **8 个**服务（上表「是」的 8 行），
  随后 `caches = Collections.unmodifiableMap(caches)`（`:63`）——表建好后只读。
- `getService(String name):48` → `get().getServiceInternal(name)`；`getServiceInternal():66-68` 只是
  `caches.get(name)`，**没有任何兜底逻辑**。

**差异说明（按当前源码，不臆测）**
- `ACCOUNT_MANAGER` 常量存在，`BAccountManagerService`
  （`Bcore/src/main/java/xin/micro/blackbox/server/accounts/BAccountManagerService.java:62`，
  `extends IBAccountManagerService.Stub`）也确实存在，但**未走 `ServiceManager` 注册路径**；客户端
  `BAccountManager.getServiceName()`（`box-client/.../client/managers/BAccountManager.java:28`）返回
  `ServicesNames.ACCOUNT_MANAGER`，于是 `BlackManager.getService()` 经 `ServicesMain` 按名取时
  会从表里拿到 `null`。这是当前源码的真实状态，不是笔误。
- `V_SERVICE` 常量同样没进表。它只被 `BindProvider` 当**缺省服务名**使用：

文件：`Bcore/src/main/java/xin/micro/blackbox/server/BindProvider.java`（`class:24`）

```
BindProvider.call("VM", arg, extras)                              :42
├─ name = extras.getString("_VM_|_server_name_")                 :47  (KEY_SERVER_NAME:27)
├─ if (TextUtils.isEmpty(name)) name = ServicesNames.V_SERVICE    :48-49  ★ 兜底在这里
└─ BundleCompat.putBinder(bundle, "_VM_|_server_",
        ServiceManager.getService(name))                          :52
```

即「缺省回退 V_SERVICE」是 **BindProvider 的行为，不是 ServiceManager 的**；而且由于表里没有
`V_SERVICE`，`ServiceManager.getService("v_service")` 返回 `null`，所以缺省调用拿到的 binder 是空。
`BindProvider.onCreate():31` 还会先 `BlackBoxSystem.getSystem().startup()`（`:36`）初始化系统。

---

### client 侧 managers ↔ server 侧 services（Binder / AIDL 对应）

client 文件在 `Bcore/box-client/src/main/java/xin/micro/blackbox/client/managers/`，server 实现在
`Bcore/src/main/java/xin/micro/blackbox/server/` 及其子包，接口来自 `box-share` 的 AIDL。

| client 门面 | AIDL 接口 | server 实现 | 服务名 |
|---|---|---|---|
| `BActivityManager.java:29` | `IBActivityManagerService.aidl` | `server/am/BActivityManagerService.java:42` (`extends IBActivityManagerService.Stub:42`) | `activity_manager` |
| `BJobManager` | `IBJobManagerService.aidl` | `server/am/BJobManagerService` | `job_manager` |
| `BPackageManager` | `IBPackageManagerService.aidl` | `server/pm/BPackageManagerService` | `package_manager` |
| `BStorageManager` | `IBStorageManagerService.aidl` | `server/os/BStorageManagerService` | `storage_manager` |
| `BUserManager` | `IBUserManagerService.aidl` | `server/user/BUserManagerService` | `user_manager` |
| `BNotificationManager` | `IBNotificationManagerService.aidl` | `server/notification/BNotificationManagerService` | `notification_manager` |
| `BLocationManager` | `IBLocationManagerService.aidl` | `server/location/BLocationManagerService` | `location_manager` |
| `BAccountManager` | `IBAccountManagerService.aidl` | `server/accounts/BAccountManagerService` | `account_manager`（未注册） |
| `BLinkManager` | `ILinkManager.aidl` | `server/link/BLinkManagerService.java:25` | `link_manager` |

`BlackManager`（`client/managers/BlackManager.java:18`）是这些门面的基类：
`getService():20` → `ServicesMain.getInstance().getService(getServiceName()):25`；`ServicesMain`
（`client/managers/ServicesMain.java:31`）用 `ProviderCall.callSafely(StubManifest.getBindProvider(),
"VM", ..., bundle)` 走 `BindProvider` 拿远程 binder，并缓存在 `services` 里，收到
`DeadObjectException` 时 `invalidate(name):66` 丢弃重取。

---

### AIDL 接口清单（`Bcore/box-share/src/main/aidl/`）

当前源码共 **26 个 `.aidl` 文件**（`find Bcore/box-share/src/main/aidl -name '*.aidl' | wc -l = 26`）。
分两组：`IBClient.aidl` 是 `:black → :pN` 的反向通道，其余是实体 Parcelable 与服务端接口。

**客户端 / 实体（13 个）**

| 路径（`相对 Bcore/box-share/src/main/aidl/`） | 用途 |
|---|---|
| `xin/micro/blackbox/client/IBClient.aidl` | `:black` 持有的访客进程 binder（attach / bindApplication） |
| `xin/micro/blackbox/entity/ClientConfig.aidl` | 进程配置，下行 `_VM_|_client_config_` |
| `xin/micro/blackbox/entity/JobRecord.aidl` | Job 调度记录 |
| `xin/micro/blackbox/entity/UnbindRecord.aidl` | unbindService 记录 |
| `xin/micro/blackbox/entity/am/PendingResultData.aidl` | 广播 pending result |
| `xin/micro/blackbox/entity/am/ReceiverData.aidl` | 广播接收数据 |
| `xin/micro/blackbox/entity/am/RunningAppProcessInfo.aidl` | 运行进程信息 |
| `xin/micro/blackbox/entity/am/RunningServiceInfo.aidl` | 运行服务信息 |
| `xin/micro/blackbox/entity/location/BCell.aidl` | 虚拟基站 |
| `xin/micro/blackbox/entity/location/BLocation.aidl` | 虚拟定位 |
| `xin/micro/blackbox/entity/pm/InstalledPackage.aidl` | 已安装包 |
| `xin/micro/blackbox/entity/pm/InstallOption.aidl` | 安装选项 |
| `xin/micro/blackbox/entity/pm/InstallResult.aidl` | 安装结果 |

**服务端接口 / 共享（13 个）**

| 路径 | 用途 |
|---|---|
| `xin/micro/blackbox/server/IEmpty.aidl` | 空接口（V_SERVICE 时代的占位） |
| `xin/micro/blackbox/server/link/ILinkManager.aidl` | link 注册表只读/控制入口 |
| `xin/micro/blackbox/server/am/IBActivityManagerService.aidl` | 虚拟 AMS |
| `xin/micro/blackbox/server/am/IBJobManagerService.aidl` | Job 服务 |
| `xin/micro/blackbox/server/location/IBLocationManagerService.aidl` | 虚拟定位服务（对应 `ServicesNames.LOCATION_MANAGER`，`BLocationManagerService` 已注册进 `ServiceManager` 表） |
| `xin/micro/blackbox/server/notification/IBNotificationManagerService.aidl` | 通知服务 |
| `xin/micro/blackbox/server/os/IBStorageManagerService.aidl` | 存储服务 |
| `xin/micro/blackbox/server/pm/BPackageSettings.aidl` | 包设置 |
| `xin/micro/blackbox/server/pm/IBPackageInstallerService.aidl` | 安装器 |
| `xin/micro/blackbox/server/pm/IBPackageManagerService.aidl` | 虚拟 PMS |
| `xin/micro/blackbox/server/user/BUserInfo.aidl` | 用户信息 |
| `xin/micro/blackbox/server/user/IBUserManagerService.aidl` | 多用户服务 |
| `xin/micro/blackbox/server/accounts/IBAccountManagerService.aidl` | 账户服务 |

---

### `BActivityManagerService.startActivity` 的入口角色

文件：`Bcore/src/main/java/xin/micro/blackbox/server/am/BActivityManagerService.java:42`

```
IBActivityManagerService.startActivity(Intent intent, int userId)     :419
└─ runWithStackLocked(userId, stack ->                                :420
       stack.startActivityLocked(userId, intent, null, null, null, -1, -1, null))
```

`BlackBoxCore.startActivity():216 → BActivityManager.startActivity():54 → (binder) → :419` 是
「点图标启动访客 App」在服务端的第一站。往下 `ActivityStack.startActivityLocked` 解析
`ActivityInfo`、决定复用/新建 task，最终 `startActivityProcess` 调
`BProcessManager.startProcessIfNeedLocked(...)`（见下）。

`IBActivityManagerService` 还有 `startActivityAms(...):424`、`restartProcess`、`initProcess`、
`acquireContentProviderClient` 等入口；`doc/AboutLaunchApk2.md` 列了触发
`startProcessIfNeedLocked` 的全部 6 个栈顶。

---

### `BProcessManager` 拉起 `:pN`：`_VM_|_init_process_`

文件：`Bcore/src/main/java/xin/micro/blackbox/server/BProcessManager.java`（`class:44`）

| 符号 | 行 | 职责 |
|---|---|---|
| `startProcessIfNeedLocked(String packageName, String processName, int userId, int vpid, int callingUid, int callingPid)` | 65 | 查 `BPackageManagerService.getApplicationInfo` → 复用已有 `ProcessRecord` / 分配 vpid / 登记 `processMap` → `initProcessL(app)` |
| `initProcessL(ProcessRecord record)` | 165 | 把 `ClientConfig` 塞进 Bundle，反向 `call` 访客进程的 StubContentProvider |
| `ProviderCall.callSafely(record.getProviderAuthority(), "_VM_|_init_process_", null, bundle)` | 170 | ★ 这次 `call` 会让系统 fork `:pN` 并触发 `BClient.initProcess`（注释「这个代码会直接触发 vapp 的 attach」） |

```
[:black]  BProcessManager.startProcessIfNeedLocked(...)                 :65
   └─ initProcessL(record)                                            :165
        ├─ bundle.putParcelable("_VM_|_client_config_", clientConfig)   :169
        ├─ ProviderCall.callSafely(authority,
        │      "_VM_|_init_process_", null, bundle)                    :170
        │      authority = "<Host>.stub_content_provider_<vpid>"
        │      （系统此时 fork :pN，attach content://...）
        │            ▼
        │   [:pN] StubContentProvider.call(...)                         StubContentProvider.java:32
        │         └─ if ("_VM_|_init_process_".equals(method))           :33
        │              BClient.getClient().initProcess(clientConfig)     :37  ★ 全局唯一调用点
        │              return bundle{ "_VM_|_client_" = BClient binder }  :40
        │            ▼
        ├─ BundleCompat.getBinder(init, "_VM_|_client_")                :171
        ├─ if (client == null || !client.isBinderAlive()) return false   :172
        └─ attachClientL(record, client)                                :175
```

`StubContentProvider.call("_VM_|_init_process_")` 是 **`BClient.initProcess` 的唯一调用点**
（依据 [doc/AboutLaunchApk2.md](../../../doc/AboutLaunchApk2.md) §0；源码
`Bcore/box-client/src/main/java/xin/micro/blackbox/client/stub/StubContentProvider.java:32-42`）。
`ProviderCall.callSafely` 默认 5 次重试（`box-share/.../utils/provider/ProviderCall.java:24`），每次重新
acquire provider，顺带把 `:black` 重新算进可感知 oom_adj、解冻 Freezer。

---

### link 服务端 Java 入口（`link_manager`）

| 类 | 文件 | 职责 |
|---|---|---|
| `BLinkManagerService` | `Bcore/src/main/java/xin/micro/blackbox/server/link/BLinkManagerService.java:25` | `extends ILinkManager.Stub`；把 native 注册表包成 Binder 服务，注册名 `LINK_MANAGER="link_manager"`；`get()` 单例，`systemReady()` 里 `LinkEncapsulation.init()`（`:51`） |
| `LinkEncapsulation` | `Bcore/src/main/java/xin/micro/blackbox/server/link/LinkEncapsulation.java` | `init()` 建 native socket 监听；`quit/quitAll/invokeClient/getClientSnapshot/setHiddenLibraries` 等 Java 门面；另含 `@Keep` 回调 `resolveClient` / `resolveByVpid` / `resolveChild` / `onClientGone` |
| `LinkNative` | `Bcore/src/main/java/xin/micro/blackbox/server/link/LinkNative.java:31` | `libbmlink.so` 的 JNI 门面；`installResolvers()` / `startSocketServer()` / `resolveClient` / `resolveConfig` / `resolveByVpid` / `resolveChild`，native 方法带 `native_` 前缀 |

注册表本体在 `:black` 的 native（`link_service.cpp`）；app 主进程只能通过
`ILinkManager` 这个 Binder 服务访问，不能直接加载 `libbmlink.so`。详见
[30-native/07-link-channel.md](../30-native/07-link-channel.md) 与 [docs/link.md](../../link.md)。

---

## :black 服务端组件 ASCII 图

```
                         ┌──────────────────────── :black 进程 ────────────────────────┐
   :app / :pN            │                                                            │
   ServicesMain ──ProviderCall("VM")──> BindProvider.call()                          │
        ▲                 │   :42   └─ name 缺省 V_SERVICE :49                         │
        │                 │              └─ ServiceManager.getService(name) :52        │
        │ (返回 binder)   │                            │                                │
        │                 │                            ▼                                │
        │                 │   ┌────────────── ServiceManager (单例 :26) ────────────┐ │
        │                 │   │  caches = unmodifiableMap            :63          │ │
        └─────────────────┼──▶│  ACTIVITY_MANAGER → BActivityManagerService :54   │ │
                          │   │  JOB_MANAGER       → BJobManagerService      :55   │ │
                          │   │  PACKAGE_MANAGER   → BPackageManagerService :56   │ │
                          │   │  STORAGE_MANAGER   → BStorageManagerService :57   │ │
                          │   │  USER_MANAGER      → BUserManagerService    :58   │ │
                          │   │  LOCATION_MANAGER  → BLocationManagerService:59   │ │
                          │   │  NOTIFICATION_MANAGER→BNotificationManagerService:60│ │
                          │   │  LINK_MANAGER      → BLinkManagerService    :62   │ │
                          │   └───────────────────────────────────────────────────┘ │
                          │                            │ AIDL Stub 实现               │
                          │   ┌────────────────────────┼──────────────────────────┐ │
                          │   │ am/      BActivityManagerService / ActivityStack / │ │
                          │   │          ActiveServices / BroadcastManager /      │ │
                          │   │          BJobManagerService / UserSpace           │ │
                          │   │ pm/      BPackageManagerService / Settings /      │ │
                          │   │          BPackageInstallerService / ...          │ │
                          │   │ user/ notification/ os/ location/ accounts/      │ │
                          │   └────────────────────────┬──────────────────────────┘ │
                          │                            │                            │
                          │   ┌────────────────────────▼──────────────────────────┐ │
                          │   │ BProcessManager :44                              │ │
                          │   │  startProcessIfNeedLocked :65                    │ │
                          │   │  initProcessL :165                               │ │
                          │   │   └─ ProviderCall.callSafely("_VM_|_init_process_")│ │
                          │   │        └─ 反向 call :pN 的 StubContentProvider    │ │
                          │   └────────────────────────┬──────────────────────────┘ │
                          │                            │                            │
                          │   ┌────────────────────────▼──────────────────────────┐ │
                          │   │ BLinkManagerService ─ LinkManager ─ LinkNative    │ │
                          │   │        ↔ libbmlink.so / link_service.cpp (native) │ │
                          │   └───────────────────────────────────────────────────┘ │
                          │   DaemonService (前台保活) / BlackBoxSystem.startup()   │
                          └────────────────────────────────────────────────────────┘
```

---

## 硬约束 / 陷阱

- **服务端必须常驻前台**：`DaemonService` 的存在是为了避免 `:black` 落进 cached bucket 被
  Android 11+ Cached Apps Freezer 冻结；冻结后 guest 的 `bindService/resolveService` 会变成
  `Transaction failed because process frozen → DeadObjectException`。
- **服务表只读**：`ServiceManager` 构造器填完 8 个就 `unmodifiableMap`，运行期不能往 `caches`
  追加服务；新增服务要改构造器（`ServiceManager.java:52-64`）。
- **`ACCOUNT_MANAGER` / `V_SERVICE` 未进表**：按当前源码，`BAccountManager` 按名取服务会拿到
  `null`；`BindProvider` 缺省回退 `V_SERVICE` 也拿不到 binder。不要假设「常量存在 = 服务可用」。
- **`_VM_|_init_process_` 是唯一 attach 入口**：任何「进程被系统直接拉起但没 `ClientConfig`」的
  场景（如 HCallbackStub 的重启分支）都必须回到 `BProcessManager.restartProcess` 补登记，
  不能绕过这条 `ContentProvider.call`。
- 取 user id 一律用 `BUserHandle.getUserId(...)`（`box-share/.../server/user/BUserHandle.java:208`），
  `UserHandle.getUserId(int)` 是 `@hide`，android.jar 里没有。

---

## 相关文件

- 启动链路：[50-guides/01-launch-flow.md](../50-guides/01-launch-flow.md)
- Native link 通道：[30-native/07-link-channel.md](../30-native/07-link-channel.md)、[docs/link.md](../../link.md)
- 共享层与 AIDL 实体：[07-share-layer.md](./07-share-layer.md)
- 模块依赖：[10-modules/Bcore.md](../10-modules/Bcore.md)
- 同目录：[01-core-entry.md](./01-core-entry.md)、[05-stub-components.md](./05-stub-components.md)
- 既有文档：[doc/AboutLaunchApk2.md](../../../doc/AboutLaunchApk2.md)、[Bcore/module.md](../../../Bcore/module.md)
