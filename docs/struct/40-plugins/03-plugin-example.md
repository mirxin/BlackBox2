# 03 — plugin-example（最小模板插件）

> `:plugin-example` 是**开新插件的起点**：三个进程入口各一个类（`ClientEntry` /
> `MainEntry` / `ServiceEntry`）+ 一个最小 `native-lib.cpp`，演示「入口实现
> `BlackBoxPlugin`、`onLoad(PluginApi)` 加载自带 so 并打 Hello World、主进程注册一块
> 纯代码界面、`onEvent` 打印事件」。复制整个目录就能改出新插件。
>
> 插件体系总览见 [README.md](./README.md)，Gradle 模块视角见
> [10-modules/plugins.md](../10-modules/plugins.md)。路径相对仓库根，行号只作定位提示，
> 按符号名 grep 才是可靠锚点。

---

## 职责 / 定位

- **id**：`example`（见 `box-plugins/plugin-example/src/main/plugin/boxplugin.json` 的 `"id": "example"`）。
- **Gradle 路径**：`:plugin-example`（`settings.gradle` 把 `projectDir` 指向
  `box-plugins/plugin-example`，模块名仍平铺）。
- **`ext.pluginId = 'example'`**（`box-plugins/plugin-example/build.gradle`），
  `namespace = 'com.example.plugin'`。
- **三个入口**：`clientEntryClass = "com.example.plugin.ClientEntry"`、
  `mainEntryClass = "com.example.plugin.MainEntry"`、
  `serviceEntryClass = "com.example.plugin.ServiceEntry"`。
- 它是唯一**同时声明三个入口**的插件，所以也是「三进程插件该怎么写」的参考实现：
  每个入口只处理本进程的事，互不干扰。

### 三个入口各自做了什么（基于真实源码）

```
ClientEntry implements BlackBoxPlugin                    ClientEntry.java
   onLoad(PluginApi api)
      ├─ Log.i(TAG, "ClientEntry.onLoad id=… process=… dir=…")
      └─ return NativeBridge.load(api.getPluginDir())    ← 加载 zip 里随包下发的 so
             System.load(<pluginDir>/lib/arm64-v8a/libexample.so)
             native_hello() → JNI Java_com_example_plugin_NativeBridge_native_1hello
             失败则 Log.e 后返回 false（宿主丢弃且不重试）
   onEvent(PluginEvent, Object...)
      └─ switch 处理 ON_CLIENT_INIT / ON_CLIENT_BIND_APPLICATION /
             BEFORE_APPLICATION_CREATE / AFTER_APPLICATION_CREATE
             （default 分支注释说明：主/服务进程事件不会派发到本入口）

MainEntry implements BlackBoxPlugin                      MainEntry.java
   onLoad(PluginApi api)
      ├─ Log.i(TAG, "MainEntry.onLoad id=… dataDir=…")
      └─ api.registerUi(new DemoUiPage(api))             ← 宿主插件列表里出现「进入」按钮
   onEvent
      └─ ON_MAIN_PROCESS_INIT 打日志

ServiceEntry implements BlackBoxPlugin                   ServiceEntry.java
   onLoad(PluginApi api)  → 只打日志，return true
   onEvent                → 只处理 ON_SERVICE_INIT
```

`DemoUiPage implements PluginUiPage`（`MainEntry` 的私有静态内部类）演示插件界面：

- `getTitle(Context)` 返回 `"Example"`（宿主 Toolbar 标题）；
- `createView(Activity)` 用代码 new 出 `LinearLayout` + `TextView` + `Button`，
  显示插件 id / 当前进程 / 数据目录；
- `onAttachHost(PluginHost)` 保存宿主，按钮点击时 `host.pickFile("*/*", callback)` 选文件、
  `host.toast(...)` 提示结果。

> `NativeBridge.load(...)` 用的是 **`System.load(绝对路径)`**，不是 `System.loadLibrary`：
> so 随 zip 解包到 `<pluginDir>/lib/arm64-v8a/`，必须按解包后的绝对路径加载。
> 三个入口共用同一个 `NativeBridge`，`load` 用 `static boolean loaded` 保证幂等。

---

## 源码结构表

全部在 `box-plugins/plugin-example/src/main/` 下（表中路径相对该目录，`java/` / `cpp/` / `plugin/`
三者同级；`boxplugin.json` 的完整路径即
`box-plugins/plugin-example/src/main/plugin/boxplugin.json`）：

| 文件 | 职责 |
|---|---|
| `java/com/example/plugin/ClientEntry.java` | 虚拟应用进程入口：加载 native、打印访客事件 |
| `java/com/example/plugin/MainEntry.java` | 宿主主进程入口：`registerUi` 注册 `DemoUiPage` + 处理 `ON_MAIN_PROCESS_INIT` |
| `java/com/example/plugin/ServiceEntry.java` | 服务进程 `:black` 入口：处理 `ON_SERVICE_INIT` |
| `java/com/example/plugin/NativeBridge.java` | `static synchronized boolean load(File pluginDir)` + `static native String native_hello()`；三个入口共用 |
| `cpp/CMakeLists.txt` | `project(example_plugin)`；`add_library(example SHARED native-lib.cpp)` + 链 `log`；注释里给出接 Dobby 时抄 kirito 的写法与 `../../../../` 层数说明 |
| `cpp/native-lib.cpp` | 最小 JNI：`Java_com_example_plugin_NativeBridge_native_1hello` 打一行 log 并返回 `"Hello World from native code"` |
| `plugin/boxplugin.json` | 元数据：六必填 + 三个入口（见下） |
| `AndroidManifest.xml` | 占位清单（不参与运行，打包只取 `classes.dex`） |
| `build.gradle` | `plugins{}` + `ext.pluginId = 'example'` + `namespace` + `apply from: box-plugins/gradle/plugin-common.gradle` |
| `README.md`（模块根 `box-plugins/plugin-example/README.md`） | 开新插件步骤、构建命令、产物清单、三进程入口表、四条硬约定、事件参数表 |

> 它**有** `src/main/cpp/CMakeLists.txt`，所以和 kirito 一样被判为含 native 插件，
> 产物 zip 里带 `lib/arm64-v8a/libexample.so`。

---

## `boxplugin.json` 完整示例

照 [`box-plugins/plugin-example/src/main/plugin/boxplugin.json`](../../../box-plugins/plugin-example/src/main/plugin/boxplugin.json)
的真实内容（逐字）：

```json
{
  "apiVersion": 2,
  "id": "example",
  "name": "Example",
  "description": "插件模板：三个进程入口 + 自带 native 库 + 打印全部 PluginEvent，复制本目录即可开新插件",
  "versionCode": 2,
  "dex": "classes.dex",
  "clientEntryClass": "com.example.plugin.ClientEntry",
  "mainEntryClass": "com.example.plugin.MainEntry",
  "serviceEntryClass": "com.example.plugin.ServiceEntry"
}
```

| 字段 | 类型 | 说明 |
|---|---|---|
| `apiVersion` | int | **必须 `= 2`**。`PluginManager.API_VERSION = 2`；不相等直接拒绝加载、插件被静默忽略 |
| `id` | String | 必须等于 zip 文件名，匹配 `[A-Za-z][A-Za-z0-9_.-]*` |
| `name` | String | 显示名 |
| `description` | String | 描述（宿主插件列表第二行） |
| `versionCode` | int | `>= 0` |
| `dex` | String | 必须匹配 `[A-Za-z0-9_.-]+\.dex`，且 zip 内存在该 entry |
| `clientEntryClass` | String? | 虚拟应用进程入口；合法全限定类名 |
| `mainEntryClass` | String? | 宿主主进程入口 |
| `serviceEntryClass` | String? | 服务进程 `:black` 入口 |

三个 `*EntryClass` 都可空，但**至少一个非空**。宿主用
`PluginDescriptor.getEntryClass(ProcessType)` 按当前进程类型取对应的那个类名，再
`classLoader.loadClass(entryClassName)` **字符串反射**加载 —— **所以绝不能开混淆**，
`box-plugins/gradle/plugin-common.gradle` 已把 debug/release 的 `minifyEnabled` 钉死 `false`。

---

## 复制这个模板开新插件

1. `cp -r box-plugins/plugin-example box-plugins/plugin-myplugin`。
2. 改 `build.gradle` 的 `ext.pluginId` → `'myplugin'`、`namespace` → 你的包名。
3. 改 `src/main/java/com/example/plugin/` 目录名与所有 `package` 语句。
4. 改 `src/main/plugin/boxplugin.json`：`id` → `"myplugin"`、`name`、三个 `*EntryClass`。
5. 在 `settings.gradle` 里加两行（照抄 `:plugin-example` 那组）：
   ```groovy
   include ':plugin-myplugin'
   project(':plugin-myplugin').projectDir = file('plugin-myplugin')
   ```
6. 有 native 代码时同步 `native-lib.cpp` 的 JNI 符号（`Java_<包名下划线化>_NativeBridge_native_1hello`）、
   `CMakeLists.txt` 的 `add_library` 名、`NativeBridge` 里加载的 so 文件名。
7. **不要开混淆**：`minifyEnabled` 必须恒为 `false`（公共脚本已钉死），因为入口类名是字符串反射加载。

---

## 陷阱

- **api1 老插件不能直接跑**：`apiVersion != 2` 直接拒绝加载，必须按新字段重新打包。
- **`id` / zip 文件名 / `ext.pluginId` 三者必须一致**，否则 `readPluginDescriptor`
  校验失败、插件被静默忽略。
- **改包名要同步四处**：`namespace` / java 包目录 / `boxplugin.json` 的三个 `*EntryClass` /
  JNI 符号。模板还多一处：`CMakeLists.txt` 的 `add_library` 名与 `NativeBridge` 里加载的
  so 文件名。
- **持久化别写 `getPluginDir()`**：那个目录每次插件升级都会被删掉重建，用
  `api.getPluginDataDir()`。
- **`onEvent` 不在主线程**，别在里面做重活；单个插件抛异常只被 catch 记日志。
- 插件**没有 unload**，`onLoad` 返回 `false` 后**不重试**。

---

## 延伸阅读

- 插件体系总览：[README.md](./README.md)
- Java ABI 与三进程加载：[20-java/06-plugin-system.md](../20-java/06-plugin-system.md)
- Gradle 层：[10-modules/plugins.md](../10-modules/plugins.md)
- 另外三个内置插件：[01-plugin-kirito.md](./01-plugin-kirito.md) /
  [02-plugin-boxdebug.md](./02-plugin-boxdebug.md) /
  [04-plugin-xposed.md](./04-plugin-xposed.md)
