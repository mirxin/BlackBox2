# 20-java / Java 层导航

> 本目录讲 BlackBox 的 **Java 侧架构**：框架入口与初始化、`:black` 服务端、Hook 框架核心、
> 系统服务代理、占位（Stub）组件、插件 ABI、以及 `box-share` 共享实体与工具。
> 入口、Hook、服务、Stub、插件五大块全部落在 `Bcore/` 的 Java 源码里；Native 侧见
> [30-native](../30-native/README.md)，整体进程模型见 [00-overview/03-process-model.md](../00-overview/03-process-model.md)。

---

## 目录导航

| 文档 | 主题 | 适合谁 |
|---|---|---|
| [01-core-entry.md](./01-core-entry.md) | 框架入口与初始化：`BlackBoxCore` 的两段初始化、`ClientMain`、`ProcessCore`/`ProcessType`、公开 API | 第一次读 Java 层的人、要接入框架的开发者 |
| [02-server.md](./02-server.md) | `:black` 服务端：全部 `BxxxManagerService`、`Services` 注册、AIDL、`_VM_|_init_process_` 拉起链路、link 服务 | 改虚拟 AMS/PMS/服务注册的人 |
| [03-hook-framework.md](./03-hook-framework.md) | **Hook 框架核心（最重要）**：`HookManager` 的 6 个注入器、`NativeBinderRegistry`/`BinderMethodHook`/`NativeCalls`、Proxy+CheckJNI 硬规则、Binder 编解码约定 | 所有会碰 hook 的人，动手前必读 |
| [04-hook-proxies.md](./04-hook-proxies.md) | 系统服务代理层：`proxies/` 49 个目录 / 62 个 `register()`、统一范式、delegate/fixer/env/provider、服务 hook 现状与死代码 | 新增或排查某个系统服务 hook 的人 |
| [05-stub-components.md](./05-stub-components.md) | Stub 占位组件：四族 + Receiver、Manifest 中的 100 个 `:pN`、为什么需要占位组件 | 排查「访客组件起不来」的人 |
| [06-plugin-system.md](./06-plugin-system.md) | 插件系统 Java ABI 与加载：七个 ABI 类、`API_VERSION=2` 硬校验、六必填 + 三进程入口、目录与启用/禁用、事件表 | 插件作者、改插件加载器的人 |
| [07-share-layer.md](./07-share-layer.md) | 共享层实体与工具：`BEnvironmentX`/`PathRedirect`/`entity`/`server`/`share`/`utils`，三个跨层关键点 | 需要跨进程传数据、改路径映射的人 |

---

## Java 层总览（三进程分布）

Java 代码按运行环境分三处。注意「同一个类在不同进程扮演不同角色」：`BlackBoxCore` 每个进程都
跑一遍，但只有 `BAppClient` 分支装 Hook，只有 `Server` 分支初始化 native link。

```
┌─────────────────────────────────────────────────────────────────────────────┐
│ :app                      宿主主进程 (ProcessType.Main)                       │
│  ─────────────────────────────────────────────────────────────────────────  │
│  app/.../view/plugins/PluginManagerActivity.java   插件管理 UI (宿主侧)      │
│  BlackBoxCore (doAttachBaseContext / doCreate)                               │
│    ├─ Main 分支: initJarEnv()（插件同步在 ProcessCore.init）                 │
│    ├─ DaemonService.start() / keepAlive()                                    │
│    └─ initService() 预热 4 个服务 binder (ServicesMain)                      │
│  BxxxManager (client 侧门面) ──Binder/AIDL──> :black 的 BxxxManagerService  │
│  BEnvironmentX / PathRedirect / ProviderCall (box-share, 三个进程都要用)     │
└─────────────────────────────────────────────────────────────────────────────┘
                    ▲ 启动访客 / 取服务                        │ Binder
                    │                                          ▼
┌─────────────────────────────────────────────────────────────────────────────┐
│ :black                    服务端进程 (ProcessType.Server)                     │
│  ─────────────────────────────────────────────────────────────────────────  │
│  Bcore/src/main/java/xin/micro/blackbox/server/                              │
│    ├─ ServiceManager        —— 一次性注册 8 个 BxxxManagerService            │
│    │    ACTIVITY/JOB/PACKAGE/STORAGE/USER/LOCATION/NOTIFICATION/LINK         │
│    ├─ BindProvider          —— ContentProvider，按名返回服务 binder            │
│    ├─ BProcessManager       —— startProcessIfNeedLocked / initProcessL        │
│    │    ProviderCall.callSafely("_VM_|_init_process_") 反向拉起 :pN          │
│    ├─ BLinkManagerService / LinkManager / LinkNative  (link_manager)          │
│    │    ↔ native libbmlink.so / link_service.cpp                              │
│    └─ DaemonService         —— 前台服务保活，避免 Cached Apps Freezer 冻结    │
│  box-share AIDL 生成的 IBxxxService.Stub 都活在这个进程                      │
└─────────────────────────────────────────────────────────────────────────────┘
                    │ "_VM_|_init_process_" (ContentProvider.call)
                    ▼
┌─────────────────────────────────────────────────────────────────────────────┐
│ :p0 .. :p99               访客进程 (ProcessType.BAppClient)                  │
│  ─────────────────────────────────────────────────────────────────────────  │
│  BClient / ClientMain                    ← BlackBoxCore 的 BAppClient 分支    │
│    ├─ ClientMain.init(): VMCore.load() → VMCore.native_fakeBuild()          │
│    │      （插件由 ProcessCore.init 触发，延迟到首次 dispatchEvent）          │
│    └─ HookManager.get().init() → injectAll()                                 │
│         ├─ NativeBinderInterceptors.install()   ← 第一步，登记全部 binder 服务 │
│         │     └─ NativeBinderRegistry / BinderMethodHook / NativeCalls       │
│         ├─ proxies/*  (62 个 register(): AM / ATMS / PM / notification …)    │
│         ├─ 6 个 IInjectHook: HCallbackStub / AppInstrumentation /            │
│         │     PermissionCacheCompat + 三个服务缺失兜底 (Lock/SystemUpdate/   │
│         │     WifiScanner)                                                   │
│         ├─ delegate / fixer / env / provider                                 │
│         └─ 插件事件派发：PluginEvent / PluginManager（ABI 在 box-share，      │
│                          ON_CLIENT_* / AFTER_APPLICATION_CREATE 等在此派发） │
│  Stub 组件家族 (box-client 源码, 声明在 Bcore 的 AndroidManifest)            │
│    StubActivity$P0..P99 / StubService$P0..P99 /                              │
│    StubContentProvider$StubContentProviderP0..P99 / StubJobService$P0..P99   │
│    StubBroadcastReceiver (1 个)                                              │
│    └─ StubContentProvider.call("_VM_|_init_process_") = BClient.initProcess  │
│       （全局唯一调用点）                                                      │
│  native: libvmpreload.so (LD_PRELOAD) / libvmcore.so (JNI 入口)              │
└─────────────────────────────────────────────────────────────────────────────┘
```

图例要点：
- `BlackBoxCore` 是**每进程一份**的单例门面（`class:60`），靠 `ProcessCore.getProcessType()` 分流。
- `:app` 与 `:pN` 的 Java 代码主要来自 `Bcore/box-client/`；`:black` 的服务实现来自 `Bcore/src/main/java/`。
- `box-share` 的实体/AIDL/路径工具/插件 ABI 被三个进程共享；插件在 `ProcessCore.init()` 里按
  `ProcessType` 各自加载（主进程注册界面、虚拟进程 hook 访客、服务进程接管系统服务）。
- 跨进程通信只有两条显式通道：`ServicesMain → BindProvider → ServiceManager`（取服务 binder）与
  `BProcessManager → ProviderCall → StubContentProvider`（拉起并 attach 访客进程）。

---

## 关键入口速查

| 入口 | 位置 | 作用 |
|---|---|---|
| `BlackBoxCore` | `Bcore/src/main/java/xin/micro/blackbox/BlackBoxCore.java` (`class:60`) | 框架门面；`doAttachBaseContext(Context):146`、`doCreate():200` 两段初始化；全部公开 API 的汇聚点 |
| `BClient` | `Bcore/box-client/src/main/java/xin/micro/blackbox/client/BClient.java` (`extends IBClient.Stub:102`) | 访客进程内被 `:black` 持有的 binder；`initProcess(ClientConfig):145`、插件事件派发点 |
| `HookManager` | `Bcore/box-client/src/main/java/xin/micro/blackbox/client/hook/HookManager.java` | 收集 `IInjectHook`；`init()` 只在虚拟进程做事：先 `NativeBinderInterceptors.install()`，再 `addInjector` 六个非 binder 注入器，最后 `injectAll()` 逐条注入 |
| `NativeBinderInterceptors` | `Bcore/box-client/src/main/java/xin/micro/blackbox/client/hook/binder/NativeBinderInterceptors.java` | `install()` —— 62 个服务 stub 的统一登记处；按 `BuildCompat` / `mirror.*.TYPE` 条件挑服务 |
| `NativeBinderRegistry` | `Bcore/box-client/src/main/java/xin/micro/blackbox/client/hook/NativeBinderRegistry.java` | 描述符 → `Interface` 登记表；`dispatch()` 完成「事务号 → 解码 → 跑 hook → 写 reply」 |
| `NativeCalls` | `Bcore/box-client/src/main/java/xin/micro/blackbox/client/hook/binder/NativeCalls.java` | ask-real 唯一入口（`call` / `callQuietly` / `callOn` / `interfaceOf` / `binderOf`） |
| `ClientMain` | `Bcore/box-client/src/main/java/xin/micro/blackbox/client/ClientMain.java` (`class:9`) | `init():20` —— `VMCore.load()` → `VMCore.native_fakeBuild()`（插件加载已移到 `ProcessCore.init()`） |

四个入口的调用顺序（`:pN`）：`BlackBoxCore.doAttachBaseContext()` → `ClientMain.init()` →
`HookManager.init()` →（稍后被 `:black` 反向调用）`BClient.initProcess()` → 访客 `Application` 起来。
详见 [01-core-entry.md](./01-core-entry.md) 与 [50-guides/01-launch-flow.md](../50-guides/01-launch-flow.md)。

---

## 阅读顺序建议

1. 先 [00-overview/03-process-model.md](../00-overview/03-process-model.md) 建立三进程模型；
2. 再 [01-core-entry.md](./01-core-entry.md) 看初始化顺序；
3. 改 hook 前必读 [03-hook-framework.md](./03-hook-framework.md)，尤其「§3.3 硬规则」与「§3.4 Binder 编解码约定」；
4. 需要服务端/插件/Stub 细节再按上表跳转。

---

## 相关文件

- 进程模型全貌：[00-overview/03-process-model.md](../00-overview/03-process-model.md)
- 启动链路专题：[50-guides/01-launch-flow.md](../50-guides/01-launch-flow.md)
- 硬约束汇总：[50-guides/02-hard-rules.md](../50-guides/02-hard-rules.md)
- Native 子系统：[30-native/README.md](../30-native/README.md)
- 插件体系：[40-plugins/README.md](../40-plugins/README.md)
- Bcore 模块分层：[10-modules/Bcore.md](../10-modules/Bcore.md)
- 系统级知识库：[AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md)（§3 全章 Java 侧）
