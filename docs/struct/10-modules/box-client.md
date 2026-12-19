# :Bcore:box-client — 访客侧 Hook 主体

> `com.android.library` 模块，`namespace xin.micro.blackbox.client`，`src/main/` 共 154 个文件
> （其中 `.java` 151 个）。这是 BlackBox 的**访客侧 Hook 主体**：系统服务代理、Instrumentation
> 替换、Stub 组件。**插件 ABI 不在本模块**（已搬到 `box-share`，见下）。运行于每个访客进程
> `:p0..:p99` 内。

配置来源：[`../../../Bcore/box-client/build.gradle`](../../../Bcore/box-client/build.gradle)。

---

## 职责 / 定位

- **Hook 系统服务**：`hook/proxies/` 下一个系统服务一个 Stub，替换访客进程看到的
  `IBinder` / `Manager` 返回值，把调用重定向到 `:black` 服务端或做隐私伪装。
- **替换运行期环境**：`hook/delegate/`（AppInstrumentation 等）、`hook/env/`、
  `hook/fixer/`，让访客 APK 以为自己正常安装运行。
- **Stub 组件**：`stub/` 下的 Activity/Service/ContentProvider/JobService/BroadcastReceiver
  是宿主 manifest 里声明的占位组件的**类定义**（声明在 `:Bcore`，见 [Bcore.md](./Bcore.md)）。
- **插件事件派发**：插件 ABI 已搬到 `Bcore/box-share/.../share/plugins/`（加载点是 `ProcessCore.init()`），
  本模块只 import 并在 `BClient` / `delegate/AppInstrumentation` 里派发事件
  （原先 `ClassInvocationStub` / `BinderInvocationStubX` 里的 `ON_PREPARE_PROXY` 派发点已删除）。
- **管理器门面**：`managers/` 下的 `BxxxManager` 是访客侧调用服务端 Binder 的门面。

### build.gradle 关键开关

| 配置项 | 值 | 说明 |
|---|---|---|
| `namespace` | `xin.micro.blackbox.client` | — |
| `aidl` | `false` | 本模块 0 个 `.aidl`（AIDL 契约在 `box-share`） |
| `prefab` | `true` | 与 native 侧协同 |
| 依赖 | `project(':Bcore:android-mirror')`、`project(':Bcore:box-share')`、`project(':Bcore:box-native')` + `androidx.appcompat:appcompat:1.7.0` | 三个项目内依赖 |

---

## 关键内容

### Java 包子包职责表（根目录 `Bcore/box-client/src/main/java/xin/micro/blackbox/client/`）

| 子包 / 文件 | 职责 |
|---|---|
| `arthook/QQHacker.java` | 特定 App 兼容 hack（QQ 日志级别） |
| `config/DeviceConfig.java` | 设备伪装配置（型号、指纹等） |
| `BClient.java` | 访客客户端 Binder（`IBClient` 实现） |
| `ClientMain.java` | **访客进程入口**（见下「初始化顺序」） |
| `hook/HookManager.java`、`IInjectHook.java`、`NativeBinderInterceptor.java`、`NativeBinderRegistry.java`、`BinderMethodHook.java`、`AidlParcelCodec.java`、`HookUtils.java` | Hook 框架核心：注入器收集（只剩 6 个非 binder 注入器）、native 拦截的 Java 半边、唯一的 hook 基类、AIDL 编解码、按名找接口方法（`HookUtils.findMethod`） |
| `hook/binder/NativeBinderInterceptors.java`、`hook/binder/NativeCalls.java` | 62 个服务 stub 的统一登记处（`install()`）+ ask-real 唯一入口（`call` / `callUnchecked` / `callQuietly` / `callOn` / `interfaceOf` / `binderOf`） |
| `hook/delegate/`（`AppInstrumentation`、`InstrumentationDelegate`、`ActivityLifecycleDelegate`、`ContentProviderDelegate`、`ServiceConnectionStubX`） | 替换 `Instrumentation` / `Activity` 生命周期 / ContentProvider / ServiceConnection（`ServiceConnectionStubX` 是 `IServiceConnection.Stub` 真实子类） |
| `hook/env/`（`VirtualRuntime`、`ClientSystemEnv`） | 访客运行期环境（Runtime、系统环境） |
| `hook/fixer/`（`ActivityFixer`、`ContextFixer`） | Activity / Context 修正（包名、资源等） |
| `hook/provider/`（`FileProvider`、`FileProviderHandler`） | 文件 Provider 的 Hook |
| `hook/proxies/`（**49 个系统服务子目录**，一个服务一个 Stub，共 62 个 `register()`） | 全部是 `public final class XxxStub { public static void register() }` + `NativeBinderRegistry.register(...)`：`am/ActivityManagerStub`、`pm/PackageManagerStub`（**范本**）、`location/LocationManagerStub`、`notification/NotificationManagerStub`、`power/PowerManagerStub`、`wifi/WifiManagerStub`、`telephony/TelephonyManagerStub`、`appops/AppOpsManagerStub`、`global/VirtualIdentity`、`global/ClassLoaderStub`、`context/providers/*` 等；`proxy-readme.md` 为说明。目录根下的 `ConstantHook` / `ReplaceCallingPkgHook` / `ReplaceFirstPkgHook` / `ReplaceLastPkgHook` / `ReplacePkgHook` 是各 Stub 共用的 hook 实现。`system/`（`LockSettingsStub` / `SystemUpdateStub` / `WifiScannerStub`）、`global/PermissionCacheCompat`、`app/HCallbackStub` 是仅剩的 `IInjectHook` |
| `managers/`（`BAccountManager`、`BActivityManager`、`BJobManager`、`BLinkManager`、`BlackManager`、`BLocationManager`、`BNotificationManager`、`BPackageManager`、`BStorageManager`、`BUserManager`、`ServicesMain`） | 访客侧各系统服务门面，`BlackManager` 基类，`ServicesMain` 汇聚 |
| `record/service/ServiceRecord.java` | 服务记录 |
| `stub/`（`StubActivity`、`StubService`、`StubContentProvider`、`StubJobService`、`StubBroadcastReceiver`、`StubManifest`、`ClientServiceManager`、`ClientJobServiceManager`、`record/*`、`stub-readme.md`） | 占位组件类 + 名字格式化（`StubManifest.FREE_COUNT=100`）+ 客户端 Service/Job 管理 + 记录类 |
| `utils/`（`AllFilesAccess`、`AppCompatCompat`、`MethodParameterUtils`） | 访客侧工具 |

> **已删除**（全量 native binder 迁移）：`hook/MethodHook.java`、`hook/ClassInvocationStub.java`、
> `hook/BinderInvocationStub.java`、`hook/BinderInvocationStubX.java`、`hook/BinderProxy.java`、
> `hook/InvocationBridgeBinder.java`、`hook/base/`（整目录，约 14 个 `*MethodHook`）、
> `hook/delegate/ServiceConnectionDelegate.java`、`proxies/libcore/OsStub.java`、
> `proxies/vm/WindowManagerStub.java`、`proxies/context/providers/VContentProvider.java`。
> 替代关系：`BinderMethodHook` + `NativeBinderRegistry`（拦截）、`NativeCalls`（ask-real）、
> `MethodParameterUtils`（参数改写）、`ProviderCallBridge`（provider 真实 Binder 外壳）。

> 插件 ABI（`BlackBoxPlugin` / `PluginApi` / `PluginDescriptor` / `PluginEvent` / `PluginManager` /
> `PluginUiPage` / `PluginHost`）**已不在本模块**，搬到了 `Bcore/box-share/src/main/java/xin/micro/blackbox/share/plugins/`：
> 加载点从 `ClientMain` 移到了 `ProcessCore.init()`，而 `ProcessCore` 在 `box-share` 里。本模块只保留
> 事件**派发**（`BClient` 与 `delegate/AppInstrumentation` 里 import
> `xin.micro.blackbox.share.plugins.*`；`ClassInvocationStub` / `BinderInvocationStubX` 的派发点已删除）。
> Xposed 也不再是 `box-client` 的依赖 ——
> 它是 `box-plugins/plugin-xposed` 插件。

> 注意 `StubManifest.java` 实际在 `client/` 根下（`xin/micro/blackbox/client/StubManifest.java`），
> 与 `stub/` 子包里的 Stub 组件类分开放；提供 `getStubActivity(index)` / `getStubService(index)` /
> `getStubAuthorities(index)` / `getBindProvider()` 等名字格式化方法。

### `ClientMain.init()` 初始化顺序

来源：`Bcore/box-client/src/main/java/xin/micro/blackbox/client/ClientMain.java`，
`public void init()` 只剩两步（**插件加载已经移出**）：

```
ClientMain.init()
  1. VMCore.load()                 // 自动调用 native_initPreload，加载 native 库
  2. VMCore.native_fakeBuild()     // 篡改 Build 指纹（设备伪装）
```

- `VMCore`（`Bcore/box-native/src/main/java/xin/micro/blackbox/client/VMCore.java`）是 native 侧
  的 JNI 锚点，`load()` / `native_fakeBuild()` 都走它。
- 虚拟应用进程的插件加载由 `ProcessCore.init()` 触发，但**真正实例化被延迟到第一次
  `PluginManager.dispatchEvent(...)`**（`PluginManager.pendingClientLoadContext`）：
  `ProcessCore.init()` 在 `ClientMain.init()` 之前，那时 `VMCore.load()` 还没跑，
  插件的 native 依赖（如 lsplant）尚不可用。第一次派发点是 `BClient.handleBindApplication`
  开头的 `ON_CLIENT_BIND_APPLICATION`。
- 插件目录来自 `box-share` 的 `BEnvironmentX.PrivateRoot.Cache.getDir()`。

---

## 硬约束 / 陷阱

- `aidl = false`：不要在 `box-client` 放 `.aidl`，Binder 接口统一在 `box-share`。
- Stub 组件**类**在本模块，但**声明**在 `:Bcore` 的 manifest；新增/改名 Stub 必须同步
  `Bcore/src/main/AndroidManifest.xml`（各 100 个 `P0..P99`）。
- 插件 `BlackBoxPlugin` / `PluginApi` 接口由宿主提供（在 `box-share`），插件模块对它只能
  `compileOnly` 依赖（见 [plugins.md](./plugins.md)），否则 `instanceof` 因重复打包失败。
- lsplant 仅供插件使用，主项目 Hook 走 Java 层代理 + Native 后端，不在本模块直接用
  LSPlant（见 [`../../../DEVELOPER.md`](../../../DEVELOPER.md)）。

---

## 延伸阅读

- Java 层全系列：[20-java/README.md](../20-java/README.md)
  - 入口 [01-core-entry.md](../20-java/01-core-entry.md)、Hook 框架 [03-hook-framework.md](../20-java/03-hook-framework.md)、
    Stub 组件 [05-stub-components.md](../20-java/05-stub-components.md)、共享层 [07-share-layer.md](../20-java/07-share-layer.md)
- 插件系统：[20-java/06-plugin-system.md](../20-java/06-plugin-system.md)、[40-plugins/README.md](../40-plugins/README.md)
- Native 侧：[box-native.md](./box-native.md)、[30-native/README.md](../30-native/README.md)
- 知识库：[`../../../AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md) §3.2 / §3.3 / §3.6
