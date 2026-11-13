# 05 / Stub 占位组件

> 讲 `Bcore/box-client/src/main/java/xin/micro/blackbox/client/stub/` 下的**占位组件（Stub）**：
> 四族 + Receiver、为什么需要它们、以及它们虽然在 `box-client` 源码里却**声明在 `Bcore` 的
> AndroidManifest**（库 manifest 合并进宿主 app）这一关键事实。
>
> 与进程 attach 相关的服务端链路见 [02-server.md](./02-server.md)，完整启动栈见
> [50-guides/01-launch-flow.md](../50-guides/01-launch-flow.md)。

---

## 职责 / 定位

Stub 组件是**宿主里预先注册、系统认识的「空壳」组件**。访客 APK 没有真正安装到系统，
`PackageManagerService` 里没有它的 Activity / Service / ContentProvider / JobService / Receiver，
因此系统不会允许启动它们。框架的做法是：

1. 在宿主 `Bcore` 的 AndroidManifest 里**预注册大量 Stub 组件**（每个跑在独立的 `:pN` 进程）；
2. 启动访客时，把「访客真实 Intent / ComponentName」翻译成「某个空闲 `StubActivity$Pn` /
   `StubService$Pn` 的 Intent」交给系统；
3. 系统按清单拉起 `:pN` 进程并实例化 Stub 组件；
4. Stub 组件在 **`:pN` 进程内部**把 Intent / ComponentName 换回访客的真实组件、
   用访客 ClassLoader 加载代码、分发生命周期（`AppInstrumentation` / `ActivityLifecycleDelegate` / 
   `ClientServiceManager`）；
5. 系统侧全程只看见「宿主声明的合法组件」，访客代码对系统不可见。

`stub-readme.md` 的原话概括：「虚拟应用的这些内容 `Activity` `Service` `JobService` `ContentProvider`
需要有寄宿的地方，所以有了 stub 目录」。

---

## 关键内容

### 组件家族与文件职责表

所有源码在 `Bcore/box-client/src/main/java/xin/micro/blackbox/client/stub/`：

| 文件 / 类 | 职责 |
|---|---|
| `StubActivity.java:22`（`extends Activity`） | 占位 Activity 基类；内部类 `P0..P99`（`:41` 起共 **100 个**）各对应一个 `:pN`。负责把 Stub Intent 还原成访客 Activity 的 Intent / `ActivityInfo`，配合 `InstrumentationDelegate` / `ActivityFixer` 走真实生命周期 |
| `StubService.java` | 占位 Service 基类；`P0..P99` 共 100 个；生命周期转发给 `ClientServiceManager` |
| `StubContentProvider.java:24`（`extends ContentProvider`） | 占位 ContentProvider 基类；内部类 `StubContentProviderP0..P99`（`:74` 起）。**`call("_VM_|_init_process_")` 是 `BClient.initProcess` 的唯一入口**（见下） |
| `StubJobService.java` | 占位 `JobService` 基类；`P0..P99` 共 100 个；Job 调度转发给 `ClientJobServiceManager` |
| `StubBroadcastReceiver.java:14`（`extends BroadcastReceiver`） | 唯一 1 个静态广播接收器；`onReceive` 用 `StubBroadcastRecord.create(intent)` 还原访客 Intent，`goAsync()` → `BActivityManager.get().scheduleBroadcastReceiver(...)` 交给虚拟 AMS 分发 |
| `ClientServiceManager.java` | `:pN` 进程内的 Service 生命周期管理器：`Map` 保存 Stub ↔ 访客 ServiceRecord，`onStartCommand` / `onBind` / `onUnbind` / `onDestroy` 转发给访客 Service |
| `ClientJobServiceManager.java`（原在 server 目录，注释「后 micro 迁移」） | `:pN` 进程内的 `JobService` 管理器：`Map<Integer, JobRecord>`，把 `onStartJob` / `onStopJob` 转发给访客 JobService（经 `BJobManager`） |
| `record/StubActivityRecord.java` | Stub Activity ↔ 访客 Activity 的映射记录（intent / info / token） |
| `record/StubServiceRecord.java` | Stub Service ↔ 访客 Service 的映射记录 |
| `record/StubBroadcastRecord.java` | Stub Broadcast ↔ 访客广播的映射记录（`create(intent)` 反序列化） |
| `stub-readme.md` | 该目录用途的简短说明 |
| `StubManifest.java`（`Bcore/box-client/src/main/java/xin/micro/blackbox/client/StubManifest.java:19`，注意在 `client/` 包、**不在** `client/stub/` 包） | 常量与命名工具：`FREE_COUNT = 100`（`:21`），按 vpid 生成 Stub 组件名 / authority / 进程名 |

`StubManifest` 的关键方法（都在 `Bcore/box-client/src/main/java/xin/micro/blackbox/client/StubManifest.java`）：

| 方法 | 行 | 生成 |
|---|---|---|
| `getBindProvider()` | 27 | `<hostPkg>.blackbox.BindProvider`（取服务 binder 用） |
| `getStubAuthorities(int index)` | 31 | `<hostPkg>.stub_content_provider_<index>` |
| `getStubActivity(int index)` | 35 | `xin.micro.blackbox.client.stub.StubActivity$P<index>` |
| `getStubService(int index)` | 39 | `xin.micro.blackbox.client.stub.StubService$P<index>` |
| `getStubJobService(int index)` | 43 | `xin.micro.blackbox.client.stub.StubJobService$P<index>` |
| `getStubFileProvider()` | 47 | `<hostPkg>.blackbox.FileProvider` |
| `getStubReceiver()` | 51 | `<hostPkg>.stub_receiver` |
| `getProcessName(int vpid)` | 55 | `<hostPkg>:p<vpid>` |
| `isStub(String msg)` | 23 | 判某 authority 是不是 Stub Provider（含 `stub_content_provider_`） |

---

### 关键事实：源码在 `box-client`，**声明在 `Bcore` 的 AndroidManifest**

清单文件：`Bcore/src/main/AndroidManifest.xml`。Gradle 库模块的 manifest 会**合并进宿主 app**，
所以这些组件最终是「宿主 APK 里已注册的合法组件」。四族占位组件按 `#region` 分段，每段 **100 个**
`P0..P99`，各自 `android:process=":p0" .. ":p99"`：

| `#region` | 清单行段 | 进程范围 | 数量 |
|---|---|---|---|
| `#region StubActivity` | `417-1119`（`:417` 起，`:422` 是 `:p0`，`:1115` 是 `:p99`） | `:p0..:p99` | 100 |
| `#region StubService` | `1121-1523`（`:1125` 是 `:p0`，`:1521` 是 `:p99`） | `:p0..:p99` | 100 |
| `#region StubContentProvider` | `1525-2027`（`:1530` 是 `:p0`，`:2025` 是 `:p99`） | `:p0..:p99` | 100 |
| `#region StubJobService` | `2029-2630`（`:2034` 是 `:p0`，`:2628` 是 `:p99`） | `:p0..:p99` | 100 |
| `StubBroadcastReceiver` | `:376`（单个 `<receiver>`） | 默认进程 | 1 |
| `#region Permission` | `:4-365` | —— | 权限声明区 |

**「100」这个数字的来源**：`StubManifest.FREE_COUNT = 100`（`:21`），即最多同时支持 100 个虚拟
进程（vpid 0..99）。`StubActivity$Pn` 在 Java 里也是 100 个内部类（`grep -c "class P[0-9]" = 100`），
与清单的 100 个 `<activity>` 一一对应。`ProcessType.BAppClient` 进程名 `:pN` 里的 `N` 就是这个 vpid
（`BProcessManager` 分配，见 [02-server.md](./02-server.md)）。

---

### `StubContentProvider.call("_VM_|_init_process_")` —— 唯一 attach 入口

文件：`Bcore/box-client/src/main/java/xin/micro/blackbox/client/stub/StubContentProvider.java:24`

```
call(method, arg, extras)                                        :32
└─ if ("_VM_|_init_process_".equals(method))                     :33
      ├─ extras.setClassLoader(ClientConfig.class.getClassLoader())   :35
      ├─ ClientConfig clientConfig = extras.getParcelable("_VM_|_client_config_")  :36
      ├─ BClient.getClient().initProcess(clientConfig)            :37  ★ 全局唯一调用点
      └─ return Bundle{ "_VM_|_client_" = BClient.getClient() }   :40
   else super.call(method, arg, extras)                          :42
```

依据 [doc/AboutLaunchApk2.md](../../../doc/AboutLaunchApk2.md) §0 的完整启动栈：
`content://<hostPkg>.stub_content_provider_<vpid>` 被 `ProviderCall.callSafely(...)` 反向 `call`
时，系统才真正 fork `:pN` 并 attach 这个 ContentProvider；`BClient.initProcess(ClientConfig)` 完成
「bindApplication → 安装 Hook → 起访客 Application」。整条链是：

```
[:black] BProcessManager.initProcessL() :165
   └─ ProviderCall.callSafely("<host>.stub_content_provider_<vpid>",
          "_VM_|_init_process_", null, bundle)                   :170
          ▼ 系统 fork :pN（attach provider）
[:pN] StubContentProvider$P<n>.call("_VM_|_init_process_", ...)  :32
          └─ BClient.initProcess(clientConfig)                   :37  ← 唯一入口
                 │
                 ├─ VMCore.load()（native，幂等）
                 ├─ ClientMain.init()（VMCore.native_fakeBuild；插件已移出）
                 ├─ HookManager.init()（装系统服务 Hook）
                 ├─ bindApplication() → 访客 Application.onCreate
                 ├─ PluginManager.dispatchEvent(ON_CLIENT_BIND_APPLICATION)  ← 首次派发
                 ├─ PluginManager.dispatchEvent(BEFORE_APPLICATION_CREATE, pkg, proc, guestCl, appInfo)
                 └─ PluginManager.dispatchEvent(AFTER_APPLICATION_CREATE, guest Application)
          ▼
[:black] attachClientL(record, binder) 拿到 IBClient             BProcessManager:175
```

**「唯一调用点」的含义**：任何「访客进程被系统直接拉起、但没有走 `BProcessManager`」的场景
（例如 `HCallbackStub` 的重启分支、外部 `content://` 访问触发的 attach），`BClient` 都没有
`ClientConfig`，`initProcess()` 不会被调用，访客 Application 起不来。所有启动路径最终都必须汇到
`BProcessManager.startProcessIfNeedLocked()`（见 [02-server.md](./02-server.md)）。

---

### 为什么需要占位组件（ASCII）

```
访客 APK：未安装到系统 ──> PackageManagerService 不认识它的组件
        │
        │ 框架翻译：把访客 Intent / ComponentName 换成 Stub 的
        ▼
宿主 AndroidManifest（Bcore/src/main/AndroidManifest.xml）
   ┌─────────────────────────────────────────────────────────────┐
   │ StubActivity$P0..P99       :p0..:p99   (100 个，已注册)       │
   │ StubService$P0..P99        :p0..:p99   (100 个，已注册)       │
   │ StubContentProviderP0..P99 :p0..:p99   (100 个，已注册)       │
   │ StubJobService$P0..P99     :p0..:p99   (100 个，已注册)       │
   │ StubBroadcastReceiver      (1 个，已注册)                      │
   └─────────────────────────────────────────────────────────────┘
        │ 系统只看见这些「宿主合法组件」，于是允许启动 :pN
        ▼
[:pN 进程内] Stub 组件 + ClientServiceManager / ClientJobServiceManager
        │  换回真实 Intent/ComponentName，用访客 ClassLoader 加载代码
        ▼
访客真实 Activity / Service / ContentProvider / JobService / Receiver 的生命周期
   （对系统不可见，对访客自己完全正常）
```

- **Activity**：`StubActivity$Pn` + `InstrumentationDelegate` / `AppInstrumentation` /
  `ActivityFixer`（见 [04-hook-proxies.md](./04-hook-proxies.md)）修 `mToken` / `mActivityInfo`；
- **Service / JobService**：`ClientServiceManager` / `ClientJobServiceManager` 按 `StubXxxRecord`
  还原并转发；
- **ContentProvider**：除进程 attach 外，`ProviderCallBridge` / `SettingsProviderStub` 接管 settings
  的虚拟读写（见 [04-hook-proxies.md](./04-hook-proxies.md) §3.5）；
- **BroadcastReceiver**：单个 `StubBroadcastReceiver` 用 `goAsync()` 把广播交给虚拟 AMS 分发，
  不在系统里为访客注册任何 receiver。

---

## 硬约束 / 陷阱

- **改 Java 类不够，必须同步改清单**：新增/删减 `Pxx` 内部类时，`Bcore/src/main/AndroidManifest.xml`
  对应 `#region` 段也要增删，否则系统找不到组件（`ActivityNotFoundException`）。库 manifest 合并机制
  是这一约束成立的前提。
- **`FREE_COUNT = 100` 是硬上限**：`StubManifest.java:21`、四族各 100 个、进程名 `:p0..:p99` 三者一致；
  `BProcessManager` 分配 vpid 时不能越界。
- **`_VM_|_init_process_` 是 `BClient.initProcess` 的唯一调用点**：不要新增「绕过 BProcessManager
  直接 attach」的路径，否则 `ClientConfig` 缺失、访客起不来。
- **Stub 组件是「壳」，不是访客代码**：生命周期/Intent 的还原发生在 `:pN` 进程内的 delegate /
  manager 里，不要在 Stub 类里直接引用访客类（ClassLoader 不同）。
- **广播只有 1 个静态 receiver**：访客的多个 receiver 由虚拟 AMS（`BroadcastManager`）在进程内
  分发，不是给每个访客 receiver 注册一个系统 receiver。

---

## 相关文件

- 启动链路（含 `_VM_|_init_process_` 完整栈）：[50-guides/01-launch-flow.md](../50-guides/01-launch-flow.md)、[doc/AboutLaunchApk2.md](../../../doc/AboutLaunchApk2.md)
- 服务端 `BProcessManager`：[02-server.md](./02-server.md)
- 服务代理 / delegate / fixer：[04-hook-proxies.md](./04-hook-proxies.md)
- Bcore 模块与清单合并：[10-modules/Bcore.md](../10-modules/Bcore.md)、[Bcore/module.md](../../../Bcore/module.md)
- 进程模型：[00-overview/03-process-model.md](../00-overview/03-process-model.md)
