# 40-plugins — 插件体系与四个内置插件

> 本目录讲 BlackBox 的**插件层**：运行期由宿主动态加载的 zip 插件、约束插件与框架交互的
> 七个 ABI 类，以及仓库内置的四个插件。这是架构分层里最外层的扩展机制。
>
> 全局导航见 [docs/struct/README.md](../README.md)，Gradle 模块视角见
> [10-modules/plugins.md](../10-modules/plugins.md)，Java 侧插件 ABI 见
> [20-java/06-plugin-system.md](../20-java/06-plugin-system.md)。
> 行号只作定位提示，**按符号名 grep 才是可靠锚点**。

---

## 目录导航

| 文档 | 插件（Gradle 路径） | 一句话 |
|---|---|---|
| [01-plugin-kirito.md](./01-plugin-kirito.md) | `:plugin-kirito` | QQ 检测修补实战插件，**含 native**，演示 LSPlant 类名伪装 + DexKit 扫描 + Dobby inline hook；只声明 `clientEntryClass` |
| [02-plugin-boxdebug.md](./02-plugin-boxdebug.md) | `:plugin-boxdebug` | 调试浮窗插件，**纯 Java**，在访客进程里搜索类 / 下 Hook / 看调用日志；只声明 `clientEntryClass` |
| [03-plugin-example.md](./03-plugin-example.md) | `:plugin-example` | 最小模板插件，**三个入口全声明**，开新插件直接复制整个目录 |
| [04-plugin-xposed.md](./04-plugin-xposed.md) | `:plugin-xposed` | Xposed 支持作为一个插件：`clientEntryClass` 装模块，`mainEntryClass` 注册管理界面 |

---

## 插件体系总览

### 插件是什么

插件**不是 APK**，而是一个 zip 归档，运行期由宿主用 `DexClassLoader` 加载。
**加载点只有一个**：`ProcessCore.init(Context)` —— 它是主进程 / 服务进程 / 虚拟应用进程
三种流程唯一的共同点：

```
ProcessCore.init(Context)                                         ProcessCore.java
  │  判定 type = Main / Server / BAppClient
  └─ PluginManager.loadPlugins(context)                           PluginManager.java
       ├─ Main       → syncInstalledPlugins(context) → loadPluginsFor(context, Main)
       ├─ Server     → loadPluginsFor(context, Server)
       └─ BAppClient → 只记 context，等第一次 dispatchEvent 时才加载
                       （那时 ClientMain.init() 已把 libvmcore 加载完）

loadPluginsFor(Context, ProcessType)                              PluginManager.java
   ├─ 扫 <virtual>/cache/plugins/*.zip → 解压到 <virtual>/cache/<id>/
   ├─ entryClassName = descriptor.getEntryClass(processType)
   │     == null → 跳过（本进程没声明入口，正常情况）
   ├─ new DexClassLoader(classes.dex, <pluginDir>/odex, nativePath,
   │                     BlackBoxPlugin.class.getClassLoader())
   ├─ loadClass(entryClassName) → isAssignableFrom 校验
   ├─ plugin.onLoad(PluginApi) → false 即丢弃且不重试
   └─ 之后只由 dispatchEvent(PluginEvent, Object...) 派给 onEvent
```

七个 ABI 类都在
`Bcore/box-share/src/main/java/xin/micro/blackbox/share/plugins/` 下
（`BlackBoxPlugin` / `PluginApi` / `PluginDescriptor` / `PluginEvent` / `PluginManager` /
`PluginUiPage` / `PluginHost`），构成插件与框架的**全部**契约：

| 类 | 关键成员 | 职责 |
|---|---|---|
| `BlackBoxPlugin` | `boolean onLoad(PluginApi api)`、`default void onEvent(PluginEvent event, Object... args)` | 插件入口接口；一个插件最多三个入口类，都实现它 |
| `PluginApi` | `getPluginId` / `getPluginDir` / `getPluginDataDir` / `getVirtualRoot` / `getHostContext` / `getProcessType` / `isMainProcess` / `isClientProcess` / `isServerProcess` / `getHostPackageName` / `getDescriptor` / `registerUi` | 传给入口的 API 门面（**实例**，每插件每进程一份） |
| `PluginDescriptor` | `apiVersion / id / name / description / versionCode / dex / clientEntryClass / mainEntryClass / serviceEntryClass` + `enabled`；`getEntryClass(ProcessType)` | `boxplugin.json` 解析结果；`enabled` 由文件名推导，不在 json 里 |
| `PluginEvent` | `ON_MAIN_PROCESS_INIT` / `ON_SERVICE_INIT` / `ON_CLIENT_INIT` / `ON_CLIENT_BIND_APPLICATION` / `BEFORE_APPLICATION_CREATE` / `AFTER_APPLICATION_CREATE`（**六个**，`ON_PREPARE_PROXY` 已删除） | 事件枚举；`args` 的参数约定写在类注释 |
| `PluginManager` | `API_VERSION`、`loadPlugins(Context)`、`loadPluginsFor(Context,ProcessType)`、`dispatchEvent(PluginEvent, Object...)`、`readDescriptor(...)`、`getUiPage(...)`、`getPluginDataDir(...)` | 宿主侧：安装 / 启停 / files→cache 同步 / 解压 / 反射加载 / 派发事件 / 界面注册表 |
| `PluginUiPage` | `getTitle(Context)` / `createView(Activity)` / `default onAttachHost(PluginHost)` | 插件注册给宿主的一块界面（纯代码 View） |
| `PluginHost` | `pickFile(String, FilePickCallback)` / `toast(CharSequence)` | 宿主提供给插件页面的能力 |

api2 只提供「**加载 + 事件回调 + 界面注册**」，**没有任何「读内存 / 下 hook」的宿主 API**：
插件要 hook 访客或框架，必须自己用 `lsplant`（Java 层）、`Dobby`（native 层）或 `DexKit`
（扫描访客 dex）。这些能力通过 `compileOnly project(':Bcore:box-client')` /
`compileOnly project(':Bcore:box-native')`（`box-plugins/gradle/plugin-common.gradle`）在编译期可见、
运行期由宿主进程提供。

### 三进程入口

`boxplugin.json` 为每种进程各留一个入口字段，**都可空**，但至少一个非空：

| 字段 | 进程 | `ProcessType` | 典型用途 |
|---|---|---|---|
| `clientEntryClass` | 虚拟应用进程 `:pN` | `BAppClient` | 拿访客包名 / 进程名 / `Application`，hook 访客类。**绝大多数插件只写这个** |
| `mainEntryClass` | 宿主主进程 | `Main` | 唯一有 UI 的进程：`registerUi(...)` 注册管理界面、读写配置 |
| `serviceEntryClass` | 服务进程 `:black` | `Server` | 承载宿主全部 binder 服务，参与系统服务代理 / 进程管理才需要 |

宿主按**当前进程类型**只 `loadClass` 对应的那一个入口类，其余入口在该进程里根本不会被
解析。所以同一个插件在主进程与虚拟应用进程里是**两个不同的对象**，静态状态不共享 ——
跨进程共享数据只能落盘，用 `PluginApi.getPluginDataDir()`。

### 四个内置插件速览

| 插件 | id | 定位 | native | 入口 |
|---|---|---|---|---|
| `:plugin-kirito` | `kirito` | QQ / 腾讯系虚拟化与注入检测修补：代理类名伪装 + DexKit 兜底定位，含 native 实战 | 有（`src/main/cpp/CMakeLists.txt`） | `client` = `com.kirito.plugin.Entry` |
| `:plugin-boxdebug` | `boxdebug` | 访客进程内全屏调试浮窗：搜类、Hook 方法与字段、看调用日志；音量上显示 / 下隐藏 | 无（纯 Java） | `client` = `com.boxdebug.Entry` |
| `:plugin-example` | `example` | 最小模板：加载自带 so、注册一块示例界面、把事件全打印，复制目录即开新插件 | 有（最小 `native-lib.cpp`） | `client` / `main` / `service` 三个都有 |
| `:plugin-xposed` | `xposed` | Xposed 支持插件：装载模块 + 管理界面 | 无（走宿主 lsplant） | `client` = `ClientEntry`、`main` = `MainEntry` |

> 四个插件的 `boxplugin.json` 都在 **`src/main/plugin/boxplugin.json`**（不是模块根的 `plugin/`）。
> `box-plugins/gradle/package-plugin.gradle` 的 `pluginJsonFile` 默认就指向该路径。
>
> `plugin-boxdebug` 的 Java 包名 `com.boxdebug` **故意与插件 id 不同**：
> `Bcore/box-client/.../core/HookRecord.java` 用 `frameClass.startsWith("com.boxdebug.")`
> 过滤自身栈帧，改包名会破坏调试浮窗的调用栈显示。

### 目录位置与 Gradle 路径

- 源码统一放在 `box-plugins/plugin-xxx/`：`build.gradle`、`src/main/java/...`、
  `src/main/cpp/...`（native 插件）、`src/main/plugin/boxplugin.json`、
  `src/main/AndroidManifest.xml`。
- 插件工程已独立为 `box-plugins/`：`box-plugins/settings.gradle` 用
  `project(':plugin-xxx').projectDir = file('plugin-xxx')`，**Gradle 路径保持平铺**
  `project(':plugin-xxx')`，命令行在 `box-plugins/` 目录下执行它自己的 `./gradlew`。
- 每个插件的 `build.gradle` 只有三行有效内容（`plugins{}` + `ext.pluginId` + `namespace`）
  加一行 `apply from: rootProject.file('box-plugins/gradle/plugin-common.gradle')`。

### 构建与产物

```bash
./gradlew :plugin-xxx:packagePlugin
```

也可直接跑 `box-plugins/plugin-xxx-build-push.sh`：先 `packagePlugin`，再
`adb push box-plugins/plugin-xxx/build/outputs/plugin/<id>.zip /sdcard`（脚本自行切到仓库根目录）。
目前有 kirito / boxdebug / xposed 三份。

产物：`box-plugins/plugin-xxx/build/outputs/plugin/<id>.zip`：

```
<id>.zip
├── boxplugin.json                  ← src/main/plugin/boxplugin.json
├── classes.dex                     ← release APK 的 classes.dex
└── lib/arm64-v8a/*.so              ← 仅 includeNativeLibraries=true 的插件才有
```

- **含 native 的插件**（kirito / example）：zip 里带自带的 `.so` 以及 Dobby shared 依赖的
  `libc++_shared.so`（`plugin-common.gradle` 的 `packagingOptions.jniLibs.pickFirsts`）。
- **纯 Java 插件**（boxdebug / xposed）：zip 里只有 `boxplugin.json` + `classes.dex`。
- 入口里用 `System.load(api.getPluginDir() + "/lib/arm64-v8a/libxxx.so")` 加载自带 so；
  宿主在加载前已把 dex 与 `.so` chmod 成只读。

### 插件界面

插件 zip 里**只有 `classes.dex`**，没有资源、没有 Activity 清单项，所以插件 UI 必须是
**纯代码 View**：

1. 插件在主进程入口 `api.registerUi(new MyUiPage())` 注册（`PluginUiPage` 实现）；
2. 宿主插件列表里出现「进入」按钮（`PluginAdapter` 按 `PluginManager.getUiPage(id) != null` 判断）；
3. 点进去由 `app/.../view/plugins/PluginUiActivity` 承载：它 `implements PluginHost`，
   把 `page.createView(Activity)` 塞进 Toolbar 下面，并提供 `pickFile` / `toast`。

参考实现见 [04-plugin-xposed.md](./04-plugin-xposed.md)（`XposedUiPage`，完整的管理界面）
与 [03-plugin-example.md](./03-plugin-example.md)（`DemoUiPage`，最小示例）。

### 三铁律（改插件前必读）

1. **依赖只用 `compileOnly`。** 插件 dex 跑在宿主的 `DexClassLoader` 里，若用 `implementation`
   把 `:Bcore:box-share` / `:Bcore:box-client` / `:Bcore:box-native` 打进插件，就会出现两份
   `BlackBoxPlugin` / `PluginApi`，与宿主 `PluginManager` 的 `isAssignableFrom` 判定类型不匹配，
   加载时直接抛异常。公共脚本已固定 `compileOnly`（`box-plugins/gradle/plugin-common.gradle`）。
2. **不能开混淆。** 宿主按 `boxplugin.json` 的 `*EntryClass` **字符串**反射加载入口类，
   一旦混淆掉 `com.xxx.ClientEntry` 或插件 ABI 类名，运行期直接 `ClassNotFoundException`。
   公共脚本把 debug 与 release 的 `minifyEnabled` 都写死 `false`。
3. **`boxplugin.json` 的 `id` 必须等于 zip 文件名**（去掉 `.zip`）。`readDescriptor` 里
   `if (!expectedId.equals(id) || !isValidId(id)) throw new IOException(...)`；
   `id` 还必须匹配 `[A-Za-z][A-Za-z0-9_.-]*`。改 id 忘了改产物名是最常见的手工错误。

### `API_VERSION = 2` 是硬校验

`PluginManager.API_VERSION = 2`。`readDescriptor` 读 `apiVersion` 后不相等直接抛
`IOException("Unsupported plugin API version: ...")` —— **插件被静默忽略**（日志
`Ignoring invalid plugin archive`）。`boxplugin.json` 的六个必填字段（`apiVersion` / `id` /
`name` / `description` / `versionCode` / `dex`）少一个、类型不对或值为空都会抛 `IOException`；
三个 `*EntryClass` 可选但至少一个非空。字段逐项约束见 [03-plugin-example.md](./03-plugin-example.md)。

### 插件能做什么 / 不能做什么

| 能做 | 不能做 |
|---|---|
| 实现 `BlackBoxPlugin.onLoad(PluginApi api)` 做一次性初始化，自带资源从 `api.getPluginDir()` 读 | **没有宿主提供的「读内存 / 下 hook」API**：hook 全靠插件自己引 lsplant / Dobby / DexKit |
| 按进程写三个入口：主进程注册界面、虚拟进程 hook 访客、服务进程接管系统服务 | 同一个插件跨进程共享静态状态（那是两个对象） |
| 收七个 `PluginEvent`，`BEFORE_APPLICATION_CREATE` 给访客 `ClassLoader` / `ApplicationInfo`，`AFTER_APPLICATION_CREATE` 给访客 `Application` | 插件自己的 `Class.forName` 看不到访客 APK 的类（父加载器是宿主的），必须借 guest `ClassLoader` |
| 用 `LSPlantHook`（`xin.micro.blackbox.lsplant`）hook Java 方法、用 `Dobby` 做 inline hook、用 `DexKitCompat` 扫描访客 dex | **没有 `unload`**：`LOADED_PLUGINS` 只增不减，`removePlugin` 只删磁盘文件，已加载的类留到进程退出 |
| 随 zip 下发 `lib/arm64-v8a/*.so` 并在 `onLoad` 里 `System.load` | **`onEvent` 不在主线程**（随 hook 点走），要自己做线程切换；单个插件抛异常只被 catch 记日志 |
| `onLoad` 返回 `false` 可主动拒绝加载（「本进程不需要我」） | `onLoad` 返回 `false` 后**不重试** |
| 用 `PluginApi.getPluginDataDir()` 持久化（升级不清空） | 往 `getPluginDir()` 写配置（每次插件升级都会删掉重建） |

> 启用 / 禁用插件 = 改文件名 `<id>.zip` ↔ `<id>.zip.disable`（`PluginManager.DISABLED_SUFFIX`），
> 没有状态文件，`PluginDescriptor.enabled` 完全由文件名推导。禁用对**已在运行**的进程不生效。

---

## 延伸阅读

| 链接 | 内容 |
|---|---|
| [20-java/06-plugin-system.md](../20-java/06-plugin-system.md) | Java 层插件 ABI：七个类、三进程入口、事件派发点、加载时机 |
| [10-modules/plugins.md](../10-modules/plugins.md) | Gradle 模块视角的插件概览、三铁律、zip 产物 |
| [30-native/02-hook-backend.md](../30-native/02-hook-backend.md) | Native hook 后端（Dobby / ShadowHook / ByteHook）总览 |
| [doc/plugin_ai.md](../../doc/plugin_ai.md) | 插件系统需求原文与 `boxplugin.json` 规范示例 |
| [box-plugins/gradle/plugin-common.gradle](../../../box-plugins/gradle/plugin-common.gradle) | 插件公共构建约定：native 自动判定、compileOnly、不混淆、arm64-v8a |
| [box-plugins/gradle/package-plugin.gradle](../../../box-plugins/gradle/package-plugin.gradle) | `registerPluginPackageTask`：把 APK 抽成插件 zip |
| [AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md) | §2.1 插件构建 / §3.6 插件系统 / §3.7 Xposed 插件 |
| [01-plugin-kirito.md](./01-plugin-kirito.md) / [02-plugin-boxdebug.md](./02-plugin-boxdebug.md) / [03-plugin-example.md](./03-plugin-example.md) / [04-plugin-xposed.md](./04-plugin-xposed.md) | 四个内置插件逐个拆解 |
