# 03 · 进程模型与初始化

> 讲清 BlackBox 的三类进程、进程类型判据、`BlackBoxCore` 的初始化顺序，
> 以及「为什么有些进程没有 java space」这一 native 事实对架构的影响。
> 分层见 [02-architecture.md](./02-architecture.md)，Java 入口细节见
> [../20-java/01-core-entry.md](../20-java/01-core-entry.md) 与 [../20-java/02-server.md](../20-java/02-server.md)。

## 职责 / 定位

BlackBox 是一个**多进程**框架：宿主主进程负责 UI，`:black` 服务端进程承载所有虚拟系统服务，
`:p0..:p99` 访客进程承载免安装运行的虚拟应用。`BlackBoxCore` 是「多进程单例」——
**每个进程各有一份 `BlackBoxCore`**（类注释 `BlackBoxCore.java:56-57`：「多进程 - 单例模式，
每个线程都会有一个 BlackBoxCore」），在 `Application.attachBaseContext()` 阶段按进程类型走不同初始化分支。

## 关键内容

### `ProcessType` enum

位置：`Bcore/box-share/src/main/java/xin/micro/blackbox/share/model/ProcessType.java` 的
`public enum ProcessType`，三个枚举值：

| 枚举值 | 含义 | 对应进程 |
|---|---|---|
| `Server` | 服务端进程（服务线程，例如通知） | `:black` |
| `BAppClient` | 虚拟应用进程（访客运行处） | `:p0` .. `:p99` |
| `Main` | 宿主主进程 | 宿主包名同名进程 |

进程名来源：`Bcore/src/main/res/values/strings.xml` 的
`<string name="black_box_service_name">:black</string>`；`Bcore/src/main/AndroidManifest.xml`
用 `android:process="@string/black_box_service_name"` 声明服务端组件，并声明 `:p0` .. `:p99`
共 100 个访客进程（`android:process=":p0"` … `":p99"`）。

### 三类进程

```
宿主 App (applicationId xin.micro.blackboxa64)
│
├─ 主进程  <包名>              → ProcessType.Main       （UI / MainActivity）
│
├─ 服务端  <包名>:black        → ProcessType.Server     （虚拟 AMS/PMS/… + DaemonService + libbmlink.so）
│
└─ 访客    <包名>:p0 .. :p99   → ProcessType.BAppClient （免安装运行的虚拟 APK）
                                    │
                                    └─ 其 fork/exec 出的原生子进程（ls / sh / logcat …）
                                       多数没有 ART / java space，仅被 libvmpreload.so 注入
```

### `ProcessCore` 判据

位置：`Bcore/box-share/src/main/java/xin/micro/blackbox/share/process/ProcessCore.java`，
`public class ProcessCore`（单例 `INSTANCE`）。

- `public void init(Context context)`（`:23`）：按当前进程名判定类型——
  `processName.equals(getHostPackageName())` → `Main`；
  `processName.endsWith(context.getString(R.string.black_box_service_name))` → `Server`；
  其余一律 `BAppClient`。进程名由 `private static String getProcessName(Context)`（`:45`）
  通过 `ActivityManager.getRunningAppProcesses()` 按 `Process.myPid()` 取。
- `public boolean isVirtualProcess()`（`:65`）：`return type == ProcessType.BAppClient`——
  「是否访客进程」的**唯一判据**，被 `HookManager.init()` 等复用。
- `public String getHostPackageName()`（`:61`）：`return selfContext.getPackageName()`。
- 另有 `isMainProcess()`（`:69`）、`isServerProcess()`（`:73`）、`getProcessType()`（`:77`）。

`BlackBoxCore` 自己也包了同名便捷方法：`isVirtualProcess()` / `isMainProcess()` / `isServerProcess()`
（`Bcore/src/main/java/xin/micro/blackbox/BlackBoxCore.java:282-292`），判断依据是字段
`private ProcessType processType;`（`:127`），由 `doAttachBaseContext()` 赋值。
`public String getHostPackageName()`（`BlackBoxCore.java:296`）与 `public static String getHostPkg()`（`:79`）
取宿主包名。

### `BlackBoxCore.doAttachBaseContext(Context)` 初始化顺序（源码事实）

位置：`Bcore/src/main/java/xin/micro/blackbox/BlackBoxCore.java`，
`public void doAttachBaseContext(Context context)`（`:146`）。调用时机：
`Application.attachBaseContext()`（在 `Application.onCreate()` 之前，类注释 `:133-145`）。

```
doAttachBaseContext(context)  [BlackBoxCore.java:146]
│
├─ 1. :148-150  if (Build.VERSION.SDK_INT >= P)
│              HiddenApiBypass.addHiddenApiExemptions("")         // :149 放开隐藏 API
├─ 2. :151      this.context = context
│    :152      String processName = getProcessName(this.context)
├─ 3. :153      ProcessCore.getInstance().init(context)            // 判进程类型
│              └─ 插件加载点：PluginManager.loadPlugins(context)
│                 按 type 分流（Main 同步+加载 / Server 直接加载 /
│                 BAppClient 延迟到第一次 dispatchEvent，等 VMCore 就绪）
│                 随后派发 ON_MAIN_PROCESS_INIT / ON_SERVICE_INIT
├─ 4. :154      processType = ProcessCore.getInstance().getProcessType()
│
├─ 5. :156-159  if (processType == Main):
│              initJarEnv()                                       // :157 释放 assets/junit.jar
│              （插件同步已上移到 ProcessCore.init，这里不再做）
│
├─ 6. :175      DaemonService.start(this.context)                  // ★ 所有进程都调，不在 Main 分支内
│              目的（:161-174 注释）：让所有进程都尝试拉起 :black 守护服务；
│              服务端必须保持前台，否则落入 cached bucket 被 Android 11+
│              Cached Apps Freezer 冻结 → guest 的 bindService/resolveService
│              变成 "Transaction failed because process frozen" → DeadObjectException。
│              且必须放在 HookManager.init() 之前：虚拟 AMS 一旦安装，guest 进程
│              的 bindService() 会被 ActivityManagerStub 改写成「绑定虚拟服务」，
│              这里的 keep-alive 绑定就会失效。
│
├─ 7. :176-186  if (processType != Server):
│                 DaemonService.keepAlive(context)                 // :179 BIND_IMPORTANT，
│                                                                //   把 :black oom_adj 抬到 PERCEPTIBLE
│               else:
│                 LinkEncapsulation.init()                        // 服务进程唯一持有
│                                                                //   native link 注册表，尽早建监听
│
└─ 8. :188-195  if (processType == BAppClient):
                   ClientMain.getInstance().init()                 // :193
                   HookManager.get().init()                        // :194 安装系统服务 Hook
```

> 注意与旧资料 / 旧行号的偏差：`DaemonService.start()` 在 `:175` **对所有进程调用**，
> 不在 `Main` 分支（`:156-159`）内；`keepAlive` 属于「`!= Server`」分支而非 `Main` 分支；
> `BAppClient` 分支在 `:188-195`（`ClientMain` `:193` / `HookManager` `:194`），
> 不是旧资料里的 `:181` / `:187`。以符号名 + 上面真实行号为准。

### `doCreate()` 与 `getProcessType()` 分支

`public void doCreate()`（`BlackBoxCore.java:200`，由 `MainActivity.onCreate()` 调用）：

- `isVirtualProcess()` → `ContentProviderDelegate.init()`（`:203`，修 ContentProvider）。
- `isMainProcess()` → `DaemonService.start(this.context)`（`:209`，仅 Main 在这里重试；
  Main 没装虚拟 AMS Hook，走真实系统 `startForegroundService`）。
- `!isServerProcess()` → `initService()`（`:212`），按 `PRELOAD_SERVICES` 逐个预热
  binder 连接（ACTIVITY / PACKAGE / STORAGE / JOB，`BlackBoxCore.java:301-319`）。

进程类型分支还有 `getProcessType()` 返回值的使用：`processType` 一旦在 `:154` 定下，
`doAttachBaseContext()` 后续的 `Main` / `Server` / `BAppClient` 三支就决定了本进程装什么、
不装什么——服务端不装访客 Hook，访客进程不建 link 监听，主进程不跑访客侧注入。

### DEVELOPER.md 的 native 事实：有些进程没有 java space

[`DEVELOPER.md`](../../../DEVELOPER.md) 原文：「native 中使用了 vmproload 覆盖 AndroidAPP
与原生 ELF 的直接执行，所以 有些进程里是没有 java space 的」。

`libvmpreload.so` 经 `LD_PRELOAD` 被注入 vapp **及其所有 exec/fork 出去的原生子进程**
（`ProcessBuilder` 起的 `ls -la /` 就是），这些进程里**没有 ART、没有 Java 代码**。
这条事实直接解释两个架构决策：

1. **link 通道不走 binder**：native 侧要当服务端，第一个 `AIBinder*` 只能来自
   `AIBinder_fromJavaBinder`（要 ART）或 servicemanager 注册（要应用域没有的 SELinux 权限）；
   binder 句柄不能经 `SCM_RIGHTS` 传递，fork 继承的 `/dev/binder` 因 `binder_proc`
   是 per-open 的也不可复用。只有 AF_UNIX socket 能覆盖所有被注入的进程
   （控制面 `SOCK_SEQPACKET` 抽象命名空间 `\0blackbox.link.<uid>`，数据面共享内存 +
   `SCM_RIGHTS` 传 fd，见 [`AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md) §4.7）。
2. **访客侧 link 没有任何 Java 代码**：身份与配置由宿主 `:black` 用 `SO_PEERCRED` 拿 pid、
   回问 Java 侧 `LinkEncapsulation.resolveClient/resolveConfig` 解析，客户端不需要 Java、
   也不需要环境变量（`AGENTS_MEMORY.md` §4.7「访客侧没有任何 Java 代码」）。

### ASCII 进程 / 初始化时序

```
Zygote
  │ fork
  ├─► 宿主主进程 (Main)
  │     Application.attachBaseContext → BlackBoxCore.doAttachBaseContext()
  │       [隐藏API豁免 → ProcessCore.init → processType=Main]
  │       [Main: initJarEnv]（插件同步/加载已在 ProcessCore.init 里按进程类型做完）
  │       [all: DaemonService.start] [!=Server: keepAlive]
  │     MainActivity.onCreate → doCreate() → initService()
  │
  ├─► :black (Server)
  │     doAttachBaseContext()
  │       [all: DaemonService.start] [==Server: LinkEncapsulation.init()]
  │       └─ System.loadLibrary("bmlink") → libbmlink.so 监听 \0blackbox.link.<uid>
  │       承载虚拟 AMS/PMS/… binder 服务（保持前台，避免 Freezer 冻结）
  │
  └─► :pN (BAppClient) —— 免安装访客 APK
        doAttachBaseContext()
          [all: DaemonService.start] [!=Server: keepAlive]
          [BAppClient: ClientMain.init() + HookManager.init() → 装虚拟 AMS]
        System.loadLibrary → libvmcore.so --DT_NEEDED--> libvmpreload.so
          └─ vm_preload_init() (constructor, BOX_VPID 门控) 装 link/hide/io/syscall
        │
        └─► fork/exec 原生子进程 (ls / sh / logcat …)  ★ 无 ART / 无 java space
              execve 包装补 LD_PRELOAD → libvmpreload.so
              └─ link_client 经 AF_UNIX socket 向 :black 的 libbmlink.so 注册
                 （不经 binder；访客侧零 Java 代码）
```

## 硬约束 / 陷阱

- **`DaemonService.start()` 必须留在 `HookManager.init()` 之前**：虚拟 AMS 安装后 guest 的
  `bindService()` 会被 `ActivityManagerStub` 改写，keep-alive 绑定失效（源码 `:172-174` 注释）。
- **`:black` 必须保持前台**：否则 Android 11+ Cached Apps Freezer 冻结服务端，guest 每次
  `bindService` 得到 `DeadObjectException`。
- **`LinkEncapsulation.init()` 只在 `Server` 分支**：服务进程是唯一持有 native link 注册表的地方，
  失败只打日志、不影响进程启动（源码 `:181-185` 注释）。
- **不要假设被注入进程有 ART / Java**：写 native 侧逻辑、设计进程间通道时按「可能没有 java space」
  处理；link 通道因此选择 socket 而非 binder。
- **行号会漂移**：本文件的 `:NNN` 只是定位提示，按 `doAttachBaseContext` / `ProcessCore.init` /
  `isVirtualProcess` 等符号名 grep 才是可靠锚点。

## 延伸阅读

| 链接 | 内容 |
|---|---|
| [./02-architecture.md](./02-architecture.md) | 分层与两大平面 / 三个 `.so` |
| [./04-build-and-deps.md](./04-build-and-deps.md) | 构建与依赖 |
| [../20-java/01-core-entry.md](../20-java/01-core-entry.md) | Java 框架入口细节 |
| [../20-java/02-server.md](../20-java/02-server.md) | `:black` 服务端 |
| [../30-native/07-link-channel.md](../30-native/07-link-channel.md) | native link 通道（为什么不用 binder） |
| [../../../DEVELOPER.md](../../../DEVELOPER.md) | 「有些进程里没有 java space」原文 |
| [../../../AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md) | §3.1 进程模型与初始化、§4.7 link 通道 |
| [../../link.md](../../link.md) | native link service 完整设计文档 |
