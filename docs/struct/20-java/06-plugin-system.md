# 06 / 插件系统（Java ABI 与加载）

> 讲 `Bcore/box-share/src/main/java/xin/micro/blackbox/share/plugins/` 下的**插件 Java ABI**：
> 七个类、硬性校验规则、目录与启用/禁用、三进程入口、加载流程、事件表与派发点。
> 插件在**三种进程**里都会被加载：宿主主进程（`Main`）、虚拟应用进程（`BAppClient`）、
> 服务进程（`Server`，即 `:black`）。
>
> 行号以**当前源码**为准；知识库 `AGENTS_MEMORY.md` §3.6 里的旧行号只作历史参考，
> 定位请按符号名 grep。

---

## 职责 / 定位

插件系统给「不改 BlackBox 本体、往任一进程里注入自定义逻辑」提供一条**极薄的 ABI**：
框架只负责把插件 zip 解压、用 `DexClassLoader` 加载、按当前进程类型实例化对应入口、
回调 `onLoad(PluginApi)` 与 `onEvent`；**不提供**任何读内存 / 下 hook 的宿主 API。
插件要 hook 访客或系统，必须自己带 lsplant / Dobby（`compileOnly` 引 `:Bcore:box-native`）。

ABI 住在 **`box-share`** 而不是 `box-client`：`ProcessCore` 在 `box-share` 里，加载点就在它
的 `init()` 上；`box-share` 又是依赖最底层，插件与宿主各进程都能无环地看到同一份类型。

七个类（`Bcore/box-share/src/main/java/xin/micro/blackbox/share/plugins/`）：

| 类 | 关键符号 | 职责 |
|---|---|---|
| `BlackBoxPlugin` | `boolean onLoad(PluginApi api)`；`default void onEvent(PluginEvent, Object...)` | 插件入口接口。`onLoad` 返回 `false` = 「本进程不需要我」，宿主安静跳过 |
| `PluginApi` | `getPluginId / getPluginDir / getPluginDataDir / getVirtualRoot / getHostContext / getProcessType / isMainProcess / isClientProcess / isServerProcess / getHostPackageName / getDescriptor / registerUi` | 传给入口的 API 门面；**实例**，每插件每进程一份 |
| `PluginDescriptor` | `final` 字段 `apiVersion / id / name / description / versionCode / dex / clientEntryClass / mainEntryClass / serviceEntryClass` + `enabled`；`getEntryClass(ProcessType)` / `hasAnyEntry()` / `describeEntries()` | `boxplugin.json` 解析结果；`enabled` 由**文件名**推导 |
| `PluginEvent` | `ON_MAIN_PROCESS_INIT` / `ON_SERVICE_INIT` / `ON_CLIENT_INIT` / `ON_CLIENT_BIND_APPLICATION` / `BEFORE_APPLICATION_CREATE` / `AFTER_APPLICATION_CREATE` | 事件枚举（**六个**）；参数约定写在类 javadoc。`ON_PREPARE_PROXY` 已删除 |
| `PluginManager` | `API_VERSION=2`、`loadPlugins(Context)`、`loadPluginsFor(Context,ProcessType)`、`dispatchEvent(...)`、`readDescriptor(...)`、`getUiPage(...)`、`getPluginDataDir(...)` | 目录管理、同步、加载、启用/禁用、事件派发、界面注册表 |
| `PluginUiPage` | `getTitle(Context)` / `createView(Activity)` / `default onAttachHost(PluginHost)` | 插件注册给宿主的一块界面（纯代码 View） |
| `PluginHost` | `pickFile(String, FilePickCallback)` / `toast(CharSequence)` | 宿主提供给插件页面的能力（插件没有自己的 Activity） |

---

## 关键内容

### `API_VERSION = 2` 硬校验

- `PluginManager.API_VERSION = 2`；`CONFIG_FILE = "boxplugin.json"`。
- `readDescriptor(...)` 里 `apiVersion != API_VERSION` 直接抛
  `IOException("Unsupported plugin API version: " + apiVersion)`。
- **api2 的变化**：`boxplugin.json` 用三个按进程区分的入口字段取代了唯一的 `mainClass`，
  入口方法从 `onLoad(File pluginDir)` 变成 `onLoad(PluginApi api)`。
  **api1 的插件不会被加载**，必须按新字段重新打包（错误信息里带
  `old plugins used mainClass and must be rebuilt`）。
- api2 仍然**没有**读内存 / 下 hook 的宿主 API：插件自己用 lsplant / Dobby
  （`compileOnly` 引 `:Bcore:box-native`），参见
  [box-plugins/gradle/plugin-common.gradle](../../../box-plugins/gradle/plugin-common.gradle)。

### 六个必填 + 三个可选入口

`boxplugin.json` 必须含下列字段，类型不对即抛 `IOException`，插件被**静默忽略**
（日志 `Ignoring invalid plugin archive <name>`）：

| 字段 | 类型 | 校验 |
|---|---|---|
| `apiVersion` | `Integer` | `!= 2` 拒绝 |
| `id` | `String` | 必须**等于 zip 文件名**（`expectedId.equals(id)`），且 `isValidId` |
| `name` | `String` | `requireString` |
| `description` | `String` | `requireString` |
| `versionCode` | `Integer` | `>= 0` |
| `dex` | `String` | 形如 `[A-Za-z0-9_.-]+\.dex`，且 zip 内存在该 entry |
| `clientEntryClass` | `String`，**可空** | 虚拟应用进程入口；合法全限定类名 |
| `mainEntryClass` | `String`，**可空** | 宿主主进程入口 |
| `serviceEntryClass` | `String`，**可空** | 服务进程 `:black` 入口 |

三个 `*EntryClass` **至少有一个非空**（全空直接拒绝），且宿主按**当前进程类型**只
`loadClass` 对应的那一个 —— 其余入口在该进程里根本不会被解析。

`isValidId(String)` = `[A-Za-z][A-Za-z0-9_.-]*`。**「id 必须等于 zip 文件名」是最常见的
手工错误**：改了 `boxplugin.json` 的 `id` 却忘了改产物名。

### 三进程入口对照

| 字段 | 进程 | `ProcessType` | 典型用途 |
|---|---|---|---|
| `clientEntryClass` | 虚拟应用进程 `:pN` | `BAppClient` | 拿访客包名 / 进程名 / `Application`，hook 访客类。**绝大多数插件只写这个** |
| `mainEntryClass` | 宿主主进程 | `Main` | 唯一有 UI 的进程：`registerUi(...)` 注册管理界面、读写配置 |
| `serviceEntryClass` | 服务进程 `:black` | `Server` | 承载宿主全部 binder 服务，参与系统服务代理 / 进程管理才需要 |

同一个插件在主进程与虚拟应用进程里是**两个不同的对象**，静态状态不共享 —— 要跨进程
共享数据只能落盘（用 `PluginApi.getPluginDataDir()`）。

### 目录与同步

| 位置 | 路径 | 由谁产生 |
|---|---|---|
| 安装包目录 | `context.getFilesDir()/plugins/<id>.zip` | `getPluginFilesDir(Context)`；`importPlugin(Context, Uri)` 写入 |
| 临时文件 | `<id>.zip.importing` | `importPlugin` 先写临时名、校验通过再改名，避免半个 zip 被当合法插件 |
| 禁用后缀 | `<id>.zip.disable` | `setPluginEnabled(...)` 改名（`DISABLED_SUFFIX=".disable"`） |
| 运行期缓存 | `<virtual>/cache/plugins/*.zip` | `syncInstalledPlugins(Context)` 从 files 同步过来（只在主进程做） |
| 解压目录 | `<virtual>/cache/<id>/` | `loadPluginsFor(...)` 解压；**每次加载前整个删掉重建** |
| 插件私有数据 | `<virtual>/cache/plugin-data/<id>/` | `getPluginDataDir(id)`；**升级不清空**，插件持久化必须用这个 |
| 优化输出 | `<pluginDir>/odex` | `DexClassLoader` 的 `optimizedDirectory` |
| native 库 | `<pluginDir>/lib/**.so` | `makePluginNativeLibrariesReadOnly(...)` |

`syncInstalledPlugins(Context)` 负责 **files → cache 的同步与孤儿清理**，要点：
- 只把 `.zip`（启用态）同步进 cache，**不把 `.zip.disable` 同步进去**；
- 清理循环会删掉禁用插件残留的 cache 副本与 `<cache>/<id>` 解压目录 —— 这是「禁用后重启虚拟
  应用即不生效」的实现点；
- 只在 `ProcessType.Main` 里被调用（`PluginManager.loadPlugins(Context)` 内部判进程类型）。

### 加载流程

加载点**只有一个**：`ProcessCore.init(Context)`（
`Bcore/box-share/src/main/java/xin/micro/blackbox/share/process/ProcessCore.java`）。
三种进程的唯一共同点就是它，所以插件加载与进程类型的判定放在一起：

```
ProcessCore.init(Context)
   ├─ 判定 type = Main / Server / BAppClient
   └─ PluginManager.loadPlugins(context)
        ├─ Main       → syncInstalledPlugins(context) → loadPluginsFor(context, Main)
        ├─ Server     → loadPluginsFor(context, Server)
        └─ BAppClient → 只记下 context（pendingClientLoadContext），先不加载
             └─ 第一次 dispatchEvent(...) 时 ensureClientPluginsLoaded()
                （那时 ClientMain.init() 已把 libvmcore 加载完，插件用 LSPlant 才安全）
```

`loadPluginsFor(Context, ProcessType)` 对每个 `<cache>/plugins/*.zip`：

```
for each archive（按文件名排序）:
  ├─ id = resolveId(archive.getName())，!isValidId → 跳过
  ├─ containsLoaded(id) → 跳过（每个进程只加载一次）
  ├─ descriptor = readDescriptor(archive, id, true)
  ├─ entryClassName = descriptor.getEntryClass(processType)
  │     == null → continue（本进程没声明入口，正常情况，不打日志）
  ├─ 删掉旧的 <cache>/<id>，重新解压
  ├─ makePluginNativeLibrariesReadOnly(<pluginDir>/lib)
  ├─ chmod dex 只读（Android 14+ 拒绝加载可写 dex）
  ├─ new DexClassLoader(dex, <pluginDir>/odex, pluginDir:pluginDir/lib/arm64-v8a,
  │                     BlackBoxPlugin.class.getClassLoader())
  ├─ entryClass = classLoader.loadClass(entryClassName)
  ├─ !BlackBoxPlugin.class.isAssignableFrom(entryClass) → throw
  ├─ plugin = entryClass.getDeclaredConstructor().newInstance()
  ├─ api = new PluginApi(descriptor, pluginDir, context, processType)
  └─ plugin.onLoad(api) ? LOADED_PLUGINS.add(...) : Log.i("Plugin declined loading ...")
  任何 Throwable → 删解压目录 + Log.e("Failed to load plugin ...")，继续下一个
```

`LOADED_PLUGINS` 是 `List<LoadedPlugin>`，**只增不减**：插件**没有 unload**，
`removePlugin` 只删磁盘文件，已加载的类留在进程里直到退出。

### 启用 / 禁用 = 改文件名

- `setPluginEnabled(Context, String id, boolean enabled)`：启用 `<id>.zip.disable → <id>.zip`，
  禁用反向改名；改完调 `syncInstalledPlugins(context)`。
- **没有状态文件**：启用状态一律由文件名推导。
- `getInstalledPlugins(Context)` **两种后缀都扫**，`PluginDescriptor.enabled` 由文件名决定，
  所以宿主 UI 能列出被禁用的插件；`loadPluginsFor` **只扫 `.zip`**，禁用插件天然不加载。
- 禁用前**已经在运行的进程不会卸载**（no unload），要重启虚拟应用才生效。

### 宿主 UI

`app/src/main/java/xin/micro/blackboxa/view/plugins/`：

- `PluginManagerActivity`：列表（`RecyclerView` + `PluginAdapter`），每行开关调
  `PluginManager.setPluginEnabled(...)`；有界面的插件额外显示「进入」按钮。
- `PluginUiActivity`：**通用插件界面宿主**，`extends BaseActivity implements PluginHost`。
  按 `EXTRA_PLUGIN_ID` 取 `PluginManager.getUiPage(id)`，把 `PluginUiPage.createView(Activity)`
  塞进 Toolbar 下面。插件没注册界面就 Toast + `finish()`。
- `PluginAdapter`：`entries` 行显示 `descriptor.describeEntries()`（`client` / `main` /
  `service` / `client+main`），`openUi` 按钮只在 `getUiPage(id) != null` 时可见。

**插件界面为什么必须是纯代码 View**：插件 zip 里只有 `classes.dex`，没有资源、没有
Activity 清单项，宿主无法 inflate 插件的布局。所以 `PluginUiPage.createView` 返回的
`View` 是插件自己在代码里 new 出来的；插件需要选文件 / 弹 Toast 时走 `PluginHost`。

### 事件表（`PluginEvent`，参数约定见类 javadoc）

| 事件 | 派发进程 | `args` | 派发点 |
|---|---|---|---|
| `ON_MAIN_PROCESS_INIT` | Main | `[0]` 宿主 `Context` | `ProcessCore.loadPlugins(Context)` |
| `ON_SERVICE_INIT` | Server | `[0]` 本进程 `Context` | 同上 |
| `ON_CLIENT_INIT` | BAppClient | `[0]` `ClientConfig` | `BClient.initProcess` 尾部 |
| `ON_CLIENT_BIND_APPLICATION` | BAppClient | `[0]` packageName、`[1]` processName | `BClient.bindApplication` 第一行 |
| `BEFORE_APPLICATION_CREATE` | BAppClient | `[0]` pkg、`[1]` proc、`[2]` 访客 `ClassLoader`、`[3]` 访客 `ApplicationInfo` | `BClient.handleBindApplication`，在 `LoadedApk.makeApplication` **之前**、`VMCore.load()` 之后 |
| `AFTER_APPLICATION_CREATE` | BAppClient | `[0]` pkg、`[1]` proc、`[2]` 访客 `Application` | `BClient.handleBindApplication`，`retryDeferredProviders` 之后 |

> **已删除：`ON_PREPARE_PROXY`**。它原先是 `[0]` 代理 `Class`、`[1]` 真实 `Class`，派发点在
> `ClassInvocationStub.injectHook()`（`BinderInvocationStubX` 路径下会连发两次）。这两个类随
> 全量 native binder 迁移一起删除，**该事件已无派发点，枚举值本身也已从 `PluginEvent` 里删掉**。
> 原本唯一的消费者是 plugin-kirito 的 `ClassNameCompat.register(...)`（靠这个事件登记
> 「代理类名 → 真实类名」），现在它没有任何调用方 —— 因为不再有 `$ProxyN` 需要伪装了。

`BEFORE_APPLICATION_CREATE` 是**新增事件**，也是「插件装 Xposed 类框架」的唯一正确时机：
模块的 `handleLoadPackage` 常常直接 hook 访客的 Application / 首个 Activity，晚于
`makeApplication` 就会错过 `attachBaseContext`。它同样替代了老版本 `BClient` 里硬编码的
`XposedSupport.install(...)` 调用 —— 宿主不再认识 Xposed。

### 派发语义（`dispatchEvent`）

- 派发前先 `ensureClientPluginsLoaded()`（虚拟应用进程的延迟加载）；
- `onEvent` **不在主线程**（随 hook 点走），插件自己做线程切换；
- 遍历 `new ArrayList<>(LOADED_PLUGINS)` 快照，**单个插件抛异常只被 catch 记日志**，
  不影响其它插件与框架。

---

## 硬约束 / 陷阱（速查）

- **`API_VERSION != 2` 直接拒绝**；api1 插件要重新打包。
- **六必填 + 三个可空入口**，`*EntryClass` 至少一个非空；`id` 必须等于 zip 文件名。
- **入口按进程类型选**：`getEntryClass(ProcessType)`，没声明就安静跳过，不是错误。
- **加载点是 `ProcessCore.init()`，唯一**。不要在各进程的初始化代码里再调
  `loadPlugins` —— `BAppClient` 的加载还必须延迟到第一次事件（等 `VMCore.load()`）。
- **`importPlugin` 必须先写 `.zip.importing` 再改名**，别直接写 `<id>.zip`。
- **dex 与 `lib/**.so` 加载前 chmod 只读**（Android 14+ 拒绝加载可写 dex）。
- **`onLoad` 返回 false 放弃、无重试**；插件**没有 unload**，`LOADED_PLUGINS` 只增不减。
- **启用/禁用靠改文件名**，不存状态文件。
- **持久化只能用 `getPluginDataDir()`**：`getPluginDir()` 每次插件升级都会被删掉重建。
- **`onEvent` 不在主线程**，单插件异常只 catch；要访问访客类必须用事件带来的访客
  `ClassLoader` / `Application.getClassLoader()`。
- **事件只有六个**，`ON_PREPARE_PROXY` 已随动态代理体系删除；插件若还在 `case
  ON_PREPARE_PROXY`，编译期就会报错（枚举值不存在）。
- 事件仍可能重复派发（`dispatchEvent` 无去重），插件事件处理保持幂等。
- 行号锚点：用符号名 grep（`readDescriptor`、`syncInstalledPlugins`、`loadPluginsFor`、
  `dispatchEvent`、`getEntryClass`、`registerUiPage`），别依赖旧版行号。

---

## 相关文件

- 插件体系总览：[40-plugins/README.md](../40-plugins/README.md)
- 内置插件：[40-plugins/01-plugin-kirito.md](../40-plugins/01-plugin-kirito.md)、[40-plugins/02-plugin-boxdebug.md](../40-plugins/02-plugin-boxdebug.md)、[40-plugins/03-plugin-example.md](../40-plugins/03-plugin-example.md)、[40-plugins/04-plugin-xposed.md](../40-plugins/04-plugin-xposed.md)
- 插件模块与构建：[10-modules/plugins.md](../10-modules/plugins.md)、[box-plugins/gradle/plugin-common.gradle](../../../box-plugins/gradle/plugin-common.gradle)
- 插件作者指引：[doc/plugin_ai.md](../../doc/plugin_ai.md)
- 同目录：[01-core-entry.md](./01-core-entry.md)（`ClientMain.init()` 现在**不再**加载插件）、[03-hook-framework.md](./03-hook-framework.md)（Hook 框架与 native binder 拦截）、[07-share-layer.md](./07-share-layer.md)（`ProcessCore` / `BEnvironmentX`）
- 知识库：[AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md) §3.6「插件系统」、§3.7「Xposed 插件」
