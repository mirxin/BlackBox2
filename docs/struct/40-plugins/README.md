# 40-plugins — 插件体系与三个内置插件

> 本目录讲 BlackBox 的**插件层**：运行期由宿主动态加载的 zip 插件、约束插件与框架交互的
> 四个 ABI 类，以及仓库内置的三个插件。这是架构分层里最外层的扩展机制。
>
> 全局导航见 [docs/struct/README.md](../README.md)，Gradle 模块视角见
> [10-modules/plugins.md](../10-modules/plugins.md)，Java 侧插件 ABI 见
> [20-java/06-plugin-system.md](../20-java/06-plugin-system.md)。
> 行号只作定位提示，**按符号名 grep 才是可靠锚点**。

---

## 目录导航

| 文档 | 插件（Gradle 路径） | 一句话 |
|---|---|---|
| [01-plugin-kirito.md](./01-plugin-kirito.md) | `:plugin-kirito` | QQ 检测修补实战插件，**含 native**，演示 LSPlant 类名伪装 + DexKit 扫描 + Dobby inline hook |
| [02-plugin-boxdebug.md](./02-plugin-boxdebug.md) | `:plugin-boxdebug` | 调试浮窗插件，**纯 Java**，在访客进程里搜索类 / 下 Hook / 看调用日志 |
| [03-plugin-example.md](./03-plugin-example.md) | `:plugin-example` | 最小模板插件，开新插件直接复制整个目录 |

---

## 插件体系总览

### 插件是什么

插件**不是 APK**，而是一个 zip 归档，运行期由宿主用 `DexClassLoader` 在虚拟客户端进程里加载：

```
虚拟客户端进程（:p0..:p99）
  │  Bcore/box-client/src/main/java/xin/micro/blackbox/client/ClientMain.java
  │    → PluginManager.loadPlugins(BEnvironmentX.PrivateRoot.Cache.getDir())
  ▼
PluginManager.loadPlugins(File cacheDir)                          PluginManager.java:231
   ├─ 扫 <cache>/plugins/*.zip → 解压到 <cache>/<id>/
   ├─ new DexClassLoader(classes.dex, <pluginDir>/odex, nativePath,
   │                     BlackBoxPlugin.class.getClassLoader())    PluginManager.java:272-273
   ├─ loadClass(descriptor.mainClass) → isAssignableFrom 校验        PluginManager.java:274-276
   ├─ plugin.onLoad(pluginDir) → false 即丢弃且不重试                 PluginManager.java:279-283
   └─ 之后只由 dispatchEvent(PluginEvent, Object...) 派给 onEvent     PluginManager.java:292-299
```

四个 ABI 类都在
`Bcore/box-client/src/main/java/xin/micro/blackbox/client/plugins/` 下
（`BlackBoxPlugin.java` / `PluginDescriptor.java` / `PluginEvent.java` / `PluginManager.java`），
构成插件与框架的**全部**契约：

| 类 | 关键成员 | 职责 |
|---|---|---|
| `BlackBoxPlugin` | `boolean onLoad(File pluginDir)`（`BlackBoxPlugin.java:6`）、`default void onEvent(PluginEvent event, Object... args)`（`BlackBoxPlugin.java:8`） | 插件入口接口；每个插件一个 `implements BlackBoxPlugin` 的入口类 |
| `PluginDescriptor` | 七个 `public final` 字段 + `enabled`（`PluginDescriptor.java:4-18`） | 从 `boxplugin.json` 解析出的元数据；`enabled` 由文件名推导，不在 json 里 |
| `PluginEvent` | `ON_CLIENT_INIT` / `ON_CLIENT_BIND_APPLICATION` / `AFTER_APPLICATION_CREATE` / `ON_PREPARE_PROXY`（`PluginEvent.java:16-20`） | 事件枚举；`args` 的参数约定写在类注释（`PluginEvent.java:3-15`） |
| `PluginManager` | `API_VERSION`、`loadPlugins(File)`、`dispatchEvent(PluginEvent, Object...)`、`readDescriptor(...)`（`PluginManager.java:38-562`） | 宿主侧：安装 / 启停 / files→cache 同步 / 解压 / 反射加载 / 派发事件 |

api1 只提供「**加载 + 事件回调**」，**没有任何「读内存 / 下 hook」的宿主 API**：插件要 hook 访客或框架，
必须自己用 `lsplant`（Java 层）、`Dobby`（native 层）或 `DexKit`（扫描访客 dex）。这些能力通过
`compileOnly project(':Bcore:box-client')` / `compileOnly project(':Bcore:box-native')`
（`gradle/plugin-common.gradle:105-109`）在编译期可见、运行期由宿主进程提供。

### 三个内置插件速览

| 插件 | id | 定位 | native | 入口 `mainClass` |
|---|---|---|---|---|
| `:plugin-kirito` | `kirito` | QQ / 腾讯系虚拟化与注入检测修补：代理类名伪装 + DexKit 兜底定位，含 native 实战 | 有（`src/main/cpp/CMakeLists.txt`） | `com.kirito.plugin.Entry` |
| `:plugin-boxdebug` | `boxdebug` | 访客进程内全屏调试浮窗：搜类、Hook 方法与字段、看调用日志；音量上显示 / 下隐藏 | 无（纯 Java） | `com.boxdebug.Entry` |
| `:plugin-example` | `example` | 最小模板：加载自带 so 打 Hello World、把四个 `PluginEvent` 全打印，复制目录即开新插件 | 有（最小 `native-lib.cpp`） | `com.example.plugin.Entry` |

> 三个插件的 `boxplugin.json` 都在 **`src/main/plugin/boxplugin.json`**（不是模块根的 `plugin/`）：
> `plugins/plugin-kirito/src/main/plugin/boxplugin.json`、
> `plugins/plugin-boxdebug/src/main/plugin/boxplugin.json`、
> `plugins/plugin-example/src/main/plugin/boxplugin.json`。
> `gradle/package-plugin.gradle:26` 的 `pluginJsonFile` 默认就指向 `src/main/plugin/boxplugin.json`。

### 目录位置与 Gradle 路径

- 源码统一放在 `plugins/plugin-xxx/`（仓库根第 2 层）：`build.gradle`、`src/main/java/...`、
  `src/main/cpp/...`（native 插件）、`src/main/plugin/boxplugin.json`、`src/main/AndroidManifest.xml`。
- `settings.gradle:18-24` 用 `project(':plugin-xxx').projectDir = new File(settingsDir, 'plugins/plugin-xxx')`
  把模块目录重定向到 `plugins/` 下，但 **Gradle 路径保持平铺** `project(':plugin-xxx')`，
  不引入 `:plugins:` 前缀。命令行 / 文档里一律写 `:plugin-kirito`、`:plugin-boxdebug`、`:plugin-example`。
- 每个插件的 `build.gradle` 只有三行有效内容（`plugins{}` + `ext.pluginId` + `namespace`）加一行
  `apply from: rootProject.file('gradle/plugin-common.gradle')`，其余全由公共脚本提供
  （`AGENTS_MEMORY.md` §2.1）。

### 构建与产物

```bash
./gradlew :plugin-xxx:packagePlugin
```

产物：`plugins/plugin-xxx/build/outputs/plugin/<id>.zip`（`gradle/package-plugin.gradle:56-60`
的 `outputDir` / `archiveName`）。`registerPluginPackageTask`（`gradle/package-plugin.gradle:11`）
从 release APK 里抽 `classes.dex`，可选地连 `lib/arm64-v8a/` 下的 `.so` 一起搬，最后写入
`boxplugin.json`：

```
<id>.zip
├── boxplugin.json                  ← src/main/plugin/boxplugin.json
├── classes.dex                     ← release APK 的 classes.dex
└── lib/arm64-v8a/*.so              ← 仅 includeNativeLibraries=true 的插件才有
```

- **含 native 的插件**（kirito / example）：zip 里带 `lib/arm64-v8a/libkirito.so` / `libexample.so`
  以及 Dobby shared 依赖的 `libc++_shared.so`（`gradle/plugin-common.gradle:96-102` 的
  `packagingOptions.jniLibs.pickFirsts`）。
- **纯 Java 插件**（boxdebug）：zip 里只有 `boxplugin.json` + `classes.dex`，没有 `lib/`。
- 入口 `onLoad(File pluginDir)` 里用 `System.load(new File(pluginDir, "lib/arm64-v8a/libxxx.so"))`
  加载自带 so；宿主在加载前已把 dex 与 `.so` chmod 成只读（`PluginManager.java:261-264`、
  `makePluginNativeLibrariesReadOnly` `PluginManager.java:350-375`）。

### 三铁律（改插件前必读）

1. **依赖只用 `compileOnly`。** 插件 dex 跑在宿主的 `DexClassLoader` 里，若用 `implementation`
   把 `:Bcore:box-client` / `:Bcore:box-native` 打进插件，就会出现两份 `BlackBoxPlugin` /
   两份 hook 类，与宿主 `PluginManager` 的 `isAssignableFrom` 判定类型不匹配，加载时直接抛异常。
   公共脚本已固定 `compileOnly`（`gradle/plugin-common.gradle:105-109`）。
2. **不能开混淆。** 宿主按 `boxplugin.json` 的 `mainClass` **字符串**反射加载入口类
   （`PluginManager.java:274` `classLoader.loadClass(descriptor.mainClass)`），一旦混淆掉
   `com.xxx.Entry` 或插件 ABI 类名，运行期直接 `ClassNotFoundException`。公共脚本把 debug 与
   release 的 `minifyEnabled` 都写死 `false`（`gradle/plugin-common.gradle:71-80`）。
3. **`boxplugin.json` 的 `id` 必须等于 zip 文件名**（去掉 `.zip`）。`readDescriptor` 里
   `if (!expectedId.equals(id) || !isValidId(id)) throw new IOException("Plugin ID must match archive filename: ...")`
   （`PluginManager.java:399-400`）；`id` 还必须匹配 `[A-Za-z][A-Za-z0-9_.-]*`
   （`isValidId`，`PluginManager.java:506-507`）。改 id 忘了改产物名是最常见的手工错误。

### `API_VERSION = 1` 是硬校验

`PluginManager.API_VERSION = 1`（`PluginManager.java:39`）。`readDescriptor`（`PluginManager.java:377-414`）
读 `apiVersion` 后 `if (apiVersion != API_VERSION) throw new IOException("Unsupported plugin API version: " + apiVersion)`
（`PluginManager.java:389-391`）——**不相等直接拒绝加载**，插件被静默忽略（日志
`Ignoring invalid plugin archive`，`PluginManager.java:86`）。`boxplugin.json` 的七个字段
（`apiVersion` / `id` / `name` / `description` / `versionCode` / `dex` / `mainClass`）少一个、
类型不对或值为空都会抛 `IOException`（`requireInteger` / `requireString`，`PluginManager.java:416-430`）。
字段逐项约束见 [03-plugin-example.md](./03-plugin-example.md)。

### 插件能做什么 / 不能做什么

| 能做 | 不能做 |
|---|---|
| 实现 `BlackBoxPlugin.onLoad(File pluginDir)` 做一次性初始化，自带资源从 `pluginDir` 读 | **没有宿主提供的「读内存 / 下 hook」API**：api1 只有事件回调，hook 全靠插件自己引 lsplant / Dobby / DexKit |
| 收四个 `PluginEvent`，`AFTER_APPLICATION_CREATE` 的 `args[2]` 是访客 `Application`，可用 `application.getClassLoader()` 解析访客 APK 的类 | 插件自己的 `Class.forName` 看不到访客 APK 的类（父加载器是宿主的），必须借 guest `ClassLoader` |
| 用 `LSPlantHook`（`xin.micro.blackbox.lsplant`）hook Java 方法、用 `Dobby` 做 inline hook、用 `DexKitCompat` 扫描访客 dex | **没有 `unload`**：`LOADED_PLUGINS` 只增不减，`removePlugin` 只删磁盘文件，已加载的类留到进程退出；静态状态要自己保证幂等 |
| 随 zip 下发 `lib/arm64-v8a/*.so` 并在 `onLoad` 里 `System.load` | **`onEvent` 不在主线程**（随 hook 点走），要自己做线程切换；单个插件抛异常只被 catch 记日志（`PluginManager.java:292-299`） |
| `onLoad` 返回 `false` 可主动拒绝加载 | `onLoad` 返回 `false` 后**不重试**（`PluginManager.java:282-284`） |

> 启用 / 禁用插件 = 改文件名 `<id>.zip` ↔ `<id>.zip.disable`（`PluginManager.DISABLED_SUFFIX = ".disable"`，
> `PluginManager.java:51`），没有状态文件，`PluginDescriptor.enabled` 完全由文件名推导
> （`PluginManager.java:306-332`）。禁用对**已在运行**的进程不生效（no unload）。

---

## 延伸阅读

| 链接 | 内容 |
|---|---|
| [20-java/06-plugin-system.md](../20-java/06-plugin-system.md) | Java 层插件 ABI：四个类、事件派发点、`BClient` 加载时机 |
| [10-modules/plugins.md](../10-modules/plugins.md) | Gradle 模块视角的插件概览、三铁律、zip 产物 |
| [30-native/02-hook-backend.md](../30-native/02-hook-backend.md) | Native hook 后端（Dobby / ShadowHook / ByteHook）总览 |
| [doc/plugin_ai.md](../../../doc/plugin_ai.md) | 插件系统需求原文与 `boxplugin.json` 规范示例 |
| [gradle/plugin-common.gradle](../../../gradle/plugin-common.gradle) | 插件公共构建约定：native 自动判定、compileOnly、不混淆、arm64-v8a |
| [gradle/package-plugin.gradle](../../../gradle/package-plugin.gradle) | `registerPluginPackageTask`：把 APK 抽成插件 zip |
| [AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md) | §2.1 插件构建 / §3.6 插件系统 / §5.5-10 插件目录重构（含 boxdebug 包名陷阱） |
| [01-plugin-kirito.md](./01-plugin-kirito.md) / [02-plugin-boxdebug.md](./02-plugin-boxdebug.md) / [03-plugin-example.md](./03-plugin-example.md) | 三个内置插件逐个拆解 |
