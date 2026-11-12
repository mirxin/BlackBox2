# 01 / 框架入口与初始化

> 讲 BlackBox Java 层的**两段初始化**：`BlackBoxCore.doAttachBaseContext(Context)`（Application
> `attachBaseContext` 时机，最早拿到 Context）与 `BlackBoxCore.doCreate()`（主 Activity
> `onCreate` 时机）。所有文件都在 `Bcore/` 的 Java 源码里，属于「框架门面 + 访客侧启动」层。

---

## 职责 / 定位

`BlackBoxCore` 是**每进程一份**的单例门面（`class:60`，`getInstance():71`）。它本身不实现虚拟
化逻辑，只做三件事：

1. 判断当前进程类型（`ProcessCore` / `ProcessType`），据此分流初始化；
2. 在最早时机绕过 Hidden API 限制、拉起守护服务、初始化 native link 注册表；
3. 在访客进程里依次启动 `ClientMain`（native + 插件）与 `HookManager`（系统服务 Hook）。

公开 API（安装 / 卸载 / 启动 / 多用户查询）也只是把调用转发给 `client/managers/` 下的
`BxxxManager`，真正实现在 `:black` 的 `BxxxManagerService`（见 [02-server.md](./02-server.md)）。

---

## 关键内容

### `BlackBoxCore.java` 文件与字段

文件：`Bcore/src/main/java/xin/micro/blackbox/BlackBoxCore.java`

| 符号 | 行 | 职责 |
|---|---|---|
| `class BlackBoxCore` | 60 | 门面类，`@SuppressLint("StaticFieldLeak")` 持有 `Context` |
| `private static BlackBoxCore instance = new BlackBoxCore()` | 63 | 饿汉单例（注释明确「多进程 - 每个线程/进程都会有一个」） |
| `getInstance()` / `get()` | 71 / 67 | 取单例（`get()` 标注 `@Deprecated`） |
| `private ProcessType processType` | 127 | 本进程类型，分流依据 |
| `doAttachBaseContext(Context)` | 146 | 主初始化，`attachBaseContext` 时调用 |
| `doCreate()` | 200 | 副初始化，主 Activity `onCreate` 时调用 |
| `isVirtualProcess()` / `isMainProcess()` / `isServerProcess()` | 282 / 286 / 290 | 对 `processType` 的封装 |
| `getHostPackageName()` | 296 | 返回 `context.getPackageName()` |
| `initJarEnv()` | 322 | 从 assets 拷出 `junit.jar` 到 `BEnvironmentX.JUNIT_JAR` 并置只读（Android 14+ 拒绝加载可写 dex） |
| `initService()` | 309 | 非服务端进程预热 4 个服务 binder（`PRELOAD_SERVICES`:301） |

---

### `doAttachBaseContext(Context):146` 完整调用顺序

> 这是整篇文档最重要的一段。源码依据 `BlackBoxCore.java:146-196`。

```
doAttachBaseContext(context)                                      :146
│
├─ if (SDK_INT >= P) HiddenApiBypass.addHiddenApiExemptions("")   :148-150
│     绕过 Android 9+ 隐藏 API 限制 → 之后所有 mirror / 反射基本可用
│
├─ this.context = context                                         :151
├─ String processName = getProcessName(this.context)              :152  (AM.getRunningAppProcesses 比对 pid)
├─ ProcessCore.getInstance().init(context)                        :153  解析进程名 → 给 type 赋值
├─ processType = ProcessCore.getInstance().getProcessType()      :154
│
├─ if (processType == ProcessType.Main)                          :156-159
│     ├─ initJarEnv()                                            :157  释放 assets/junit.jar
│     └─ PluginManager.syncInstalledPlugins(context)            :158  files/plugins → cache/plugins
│
├─ DaemonService.start(this.context)                              :175  ★ 所有进程都调用
│     注释 :161-174：拉起 :black 守护服务，避免 Cached Apps Freezer 把服务端冻结
│     必须放在 HookManager.init() 之前，否则虚拟 AMS 会改写 bindService 使 keep-alive 失效
│
├─ if (processType != ProcessType.Server)                        :176-186
│     ├─ DaemonService.keepAlive(this.context)                   :179  非服务端：BIND_IMPORTANT 抬 oom_adj
│     └─ else  (即 Server 分支)                                 :180-186
│           └─ LinkEncapsulation.init()                              建 native link socket 监听
│
└─ if (processType == ProcessType.BAppClient)                    :188-195
      ├─ ClientMain.getInstance().init()                         :193  native + 插件
      └─ HookManager.get().init()                                :194  装全部系统服务 Hook
```

**分流要点**
- `DaemonService.start()` 在**所有进程**调用（不是只在 Main 分支），这是 `:black` 被顺带创建的兜底。
- `LinkEncapsulation.init()` 只在 `Server` 分支：`:black` 是唯一持有 native link 注册表的地方。
- `ClientMain.init()` + `HookManager.init()` 只在 `BAppClient` 分支；`HookManager.init():99` 内部又
  用 `ProcessCore.getInstance().isVirtualProcess()` 包了一层，两处是同一判据。
- 守护/保活必须在 `HookManager.init()` **之前**：一旦虚拟 AMS 装上，访客进程里的 `bindService()`
  会被 `ActivityManagerStub` 改写成「绑定虚拟服务」，这里的 keep-alive 绑定就失效。

---

### `doCreate():200` 分支

```
doCreate()                                                        :200
├─ if (isVirtualProcess())  ContentProviderDelegate.init()        :202-203  修 contentProvider
├─ if (isMainProcess())     DaemonService.start(this.context)     :208-209  仅 Main 重试前台服务
│     （BAppClient 的 startService 会被 ActivityManagerStub 改写，拉起已在
│       doAttachBaseContext() 的 Hook 安装前完成，故此处不重试）
└─ if (!isServerProcess())  initService()                         :211-212  预热 4 个服务 binder
```

`initService():309` 逐个 `try/catch` 地 `ServicesMain.getInstance().getService(serviceName)`，
服务清单 `PRELOAD_SERVICES`:301 = `ACTIVITY_MANAGER / PACKAGE_MANAGER / STORAGE_MANAGER / JOB_MANAGER`
（常量定义在 `Bcore/box-share/src/main/java/xin/micro/blackbox/share/model/ServicesNames.java`）。

---

### `ClientMain.init()` 顺序（访客侧 native + 插件）

文件：`Bcore/box-client/src/main/java/xin/micro/blackbox/client/ClientMain.java`（`class:9`）

```
ClientMain.getInstance().init()                                   :20
├─ VMCore.load()                                                 :23
│     System.loadLibrary("vmcore") → native_initPreload()（native preload 初始化，幂等）
├─ VMCore.native_fakeBuild()                                            :24
│     覆写 android.os.Build 静态字段（BRAND/MODEL/... 反检测）
└─ PluginManager.loadPlugins(BEnvironmentX.PrivateRoot.Cache.getDir())   :25
      从 <cache>/plugins/*.zip 解压并加载插件（见 06-plugin-system.md）
```

- `VMCore` 在 `Bcore/box-native/src/main/java/xin/micro/blackbox/client/VMCore.java`（`load():16`、
  `native_fakeBuild():58`），是访客侧 JNI 入口（`libvmcore.so`）。
- 知识库指出加载时机在 `Loader.hookLog()`（日志 hook 示例，
  `Bcore/box-client/src/main/java/xin/micro/blackbox/client/arthook/Loader.java:24`）**之后**；
  但当前 `ClientMain.init()` 源码里只有上面三行，`Loader.hookLog()` 未在此文件被调用（见文末「疑点」）。
  可确定的结论：在 `onLoad` 时 `VMCore` 已 load，native 侧可用，但还没到
  `AFTER_APPLICATION_CREATE`，此时拿不到 guest `Application`。
- `VMCore.load()` 在 `BClient.initProcess()` 里还会被重复调一次（有 `loaded` 标志保护，幂等）。

---

### `ProcessCore` / `ProcessType` / `isVirtualProcess()`

文件：`Bcore/box-share/src/main/java/xin/micro/blackbox/share/process/ProcessCore.java`（`class:13`）

| 符号 | 行 | 职责 |
|---|---|---|
| `ProcessCore.getInstance()` | 37 | 返回 `INSTANCE`（饿汉单例，`:14`） |
| `void init(Context)` | 23 | 取进程名并对包名判类型：`== 宿主包名 → Main`；`endsWith(@string/black_box_service_name) → Server`；否则 `BAppClient` |
| `boolean isVirtualProcess()` | 65 | `type == ProcessType.BAppClient` |
| `isMainProcess()` / `isServerProcess()` | 69 / 73 | 同上判据 |
| `ProcessType getProcessType()` | 77 | 返回 `type` |
| `String getHostPackageName()` | 61 | `selfContext.getPackageName()` |

文件：`Bcore/box-share/src/main/java/xin/micro/blackbox/share/model/ProcessType.java`（`enum:6`）
—— 三个值 `Server` / `BAppClient` / `Main`，分别对应 `:black` / `:pN` / `:app`。

`isVirtualProcess()` 是**整个 Hook 框架的唯一判据**：`HookManager.init():100`、`MethodHook.isEnable()`
（`MethodHook.java:31`）、`BinderMethodHook.isEnable()`（`BinderMethodHook.java:24`）都用它，
保证「宿主 / 服务端进程里不装、也不启用任何访客 Hook」。

---

### 公开 API 列表（`BlackBoxCore.java`）

| 方法 | 行 | 转发到 |
|---|---|---|
| `startActivity(Intent, int userId)` | 216 | `BActivityManager.get().startActivity(...)` |
| `launchApk(String packageName, int userId)` | 220 | 先 `BPackageManager.getLaunchIntentForPackage(...)`，再 `startActivity(...)` |
| `isInstalled(String, int)` / `uninstallPackageAsUser` / `uninstallPackage` | 229 / 233 / 237 | `BPackageManager` |
| `installPackageAsUser(String / File / Uri, int)` | 241 / 252 / 257 | `BPackageManager.installPackageAsUser(...)` + `InstallOption.installBySystem()/installByStorage()` |
| `getInstalledApplications(int, int)` / `getInstalledPackages(int, int)` | 262 / 266 | `BPackageManager` |
| `getUsers()` / `createUser(int)` / `deleteUser(int)` | 270 / 274 / 278 | `BUserManager` |
| `isVirtualProcess()` / `isMainProcess()` / `isServerProcess()` | 282 / 286 / 290 | `processType` 判据 |

静态门面还有 `getPackageManager():75`、`getHostPkg():79`、`getContext():83`、`mainThread():87`
（`ActivityThread.currentActivityThread.call()`）以及各 `getBXxxManager()`（`:91-109`）。

---

## 初始化时序（ASCII）

```
[任意进程] Application.attachBaseContext()
        │
        ▼
BlackBoxCore.doAttachBaseContext()  ── HiddenApiBypass / ProcessCore.init / getProcessType
        │
        ├───────────── Main ─────────────┬────────── Server ──────────┬──────── BAppClient ─────────┐
        │ initJarEnv + syncPlugins       │ LinkEncapsulation.init()   │ ClientMain.init()         │
        │ DaemonService.start            │ DaemonService.start        │  VMCore.load/native_fakeBuild    │
        │ keepAlive                      │                            │  loadPlugins              │
        │ initService (doCreate)         │                            │ HookManager.init()        │
        │                               │                            │  → injectAll() 装 Hook    │
        ▼                               ▼                            ▼                          │
:app UI / 插件管理 UI           :black 服务就绪 / link 监听      :pN 等待被 attach             │
                                                                                              │
                         :black 的 BProcessManager.initProcessL() 通过                        │
                         ProviderCall.callSafely("_VM_|_init_process_") ────────────────────┘
                                      ▼
                         StubContentProvider.call → BClient.initProcess()
                                      ▼  bindApplication / guest Application.onCreate
                         PluginManager.dispatchEvent(AFTER_APPLICATION_CREATE, guest Application)
```

---

## 硬约束 / 陷阱

- **顺序不可换**：`DaemonService.start/keepAlive()` 必须在 `HookManager.init()` 之前；否则虚拟 AMS
  改写 `bindService` 后保活绑定失效，`:black` 被 Cached Apps Freezer 冻结。
- **`HiddenApiBypass.addHiddenApiExemptions("")` 必须在所有 mirror 反射之前**（`:148`），否则
  Android 9+ 的隐藏 API 限制会让 `Singleton` / `IActivityTaskManager` 等 mirror 全部拿不到。
- **初始化分两段**：`doAttachBaseContext()` 在每个进程都跑；`doCreate()` 是主 Activity 时机，
  不要误以为所有进程都会走到 `initService()`——它只在 `!isServerProcess()` 时执行。
- **`isVirtualProcess()` 是 Hook 的唯一开关**：任何新 Hook 都不要自己用进程名硬判，统一走
  `ProcessCore` / `MethodHook.isEnable()`。
- 行号会漂移，按符号名（如 `doAttachBaseContext`、`injectAll`、`isVirtualProcess`）grep 才是可靠锚点。

---

## 相关文件

- 进程模型：[00-overview/03-process-model.md](../00-overview/03-process-model.md)
- 一次完整启动链路：[50-guides/01-launch-flow.md](../50-guides/01-launch-flow.md)
- Bcore 模块依赖：[10-modules/Bcore.md](../10-modules/Bcore.md)
- 同目录：[02-server.md](./02-server.md)（服务端）、[03-hook-framework.md](./03-hook-framework.md)（Hook 框架）、[06-plugin-system.md](./06-plugin-system.md)（插件加载）
- 既有文档：[doc/AboutLaunchApk2.md](../../../doc/AboutLaunchApk2.md)（启动访客 App 的完整调用栈）、[Bcore/module.md](../../../Bcore/module.md)
- 知识库：[AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md) §3.1「进程模型与初始化」
