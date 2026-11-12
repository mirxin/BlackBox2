# 03 — plugin-example（最小模板插件）

> `:plugin-example` 是**开新插件的起点**：只保留一个 `Entry.java` + 一个最小
> `native-lib.cpp`，演示「插件入口实现 `BlackBoxPlugin`、`onLoad` 加载自带 so 并打
> Hello World、`onEvent` 把四个 `PluginEvent` 全部打印」。复制整个目录就能改出新插件。
>
> 插件体系总览见 [README.md](./README.md)，Gradle 模块视角见
> [10-modules/plugins.md](../10-modules/plugins.md)。路径相对仓库根，行号只作定位提示，
> 按符号名 grep 才是可靠锚点。

---

## 职责 / 定位

- **id**：`example`（见 `plugins/plugin-example/src/main/plugin/boxplugin.json` 的 `"id": "example"`）。
- **Gradle 路径**：`:plugin-example`（`settings.gradle:20,24` 把 `projectDir` 指向
  `plugins/plugin-example`，模块名仍平铺）。
- **`ext.pluginId = 'example'`**（`plugins/plugin-example/build.gradle:7`），
  `namespace = 'com.example.plugin'`（`build.gradle:10`）。
- **入口**：`mainClass = "com.example.plugin.Entry"`。
- 它是 0.8.12-W 插件目录重构里「以 kirito 为蓝本重置」出来的模板：只留 `Entry.java` +
  最小 `native-lib.cpp`，`Entry` 把四个事件全打印、native 只回一句 Hello
  （`AGENTS_MEMORY.md` §8 变更记录）。

### `Entry` 做了什么（基于真实源码）

```
onLoad(File pluginDir)                                            Entry.java:29-41
   ├─ new File(pluginDir, "lib/arm64-v8a/libexample.so")
   ├─ System.load(nativeLibrary.getAbsolutePath())   ← 加载 zip 里随包下发的 so
   ├─ Log.i(TAG, "Hello World from plugin: " + native_hello())
   │     native_hello() → JNI Java_com_example_plugin_Entry_native_1hello
   │     → 返回 "Hello World from native code"                   native-lib.cpp:10-14
   └─ return true（异常则 Log.e 后 return false，宿主丢弃且不重试）

onEvent(PluginEvent event, Object... args)                       Entry.java:44-69
   └─ switch 四个事件全部 Log.i 打印：
        ON_CLIENT_INIT              args[0] = ClientConfig
        ON_CLIENT_BIND_APPLICATION  args[0] = 包名, args[1] = 进程名
        AFTER_APPLICATION_CREATE    args[2] = guest Application
        ON_PREPARE_PROXY            args[0] = 代理 Class, args[1] = 真实 Class
```

> 源码用的是 **`System.load(绝对路径)`**（`Entry.java:32-33`），不是 `System.loadLibrary`：
> so 随 zip 解包到 `<pluginDir>/lib/arm64-v8a/`，必须按解包后的绝对路径加载。
> `plugins/plugin-example/README.md:44-45` 也是写 `System.load 自带 so`。

---

## 源码结构表

全部在 `plugins/plugin-example/src/main/` 下（表中路径相对该目录，`java/` / `cpp/` / `plugin/`
三者同级；`boxplugin.json` 的完整路径即 `plugins/plugin-example/src/main/plugin/boxplugin.json`）：

| 文件 | 职责 |
|---|---|
| `java/com/example/plugin/Entry.java` | 唯一 Java 类：`implements BlackBoxPlugin`，`onLoad` 加载 so 打 Hello World，`onEvent` 打印四个事件；`private static native String native_hello()`（`Entry.java:71`，声明在文件末尾） |
| `cpp/CMakeLists.txt` | `project(example_plugin)`；`add_library(example SHARED native-lib.cpp)` + 链 `log`（`CMakeLists.txt:15-18`）；注释里给出接 Dobby 时抄 kirito 的写法与 `../../../../` 层数说明（`CMakeLists.txt:4-13`） |
| `cpp/native-lib.cpp` | 最小 JNI：`Java_com_example_plugin_Entry_native_1hello` 打一行 log 并返回 `"Hello World from native code"`（`native-lib.cpp:10-14`） |
| `plugin/boxplugin.json` | 七字段元数据（见下） |
| `AndroidManifest.xml` | 占位清单（不参与运行，打包只取 `classes.dex`） |
| `build.gradle` | `plugins{}` + `ext.pluginId = 'example'` + `namespace` + `apply from: gradle/plugin-common.gradle` |
| `README.md`（模块根 `plugins/plugin-example/README.md`） | 开新插件步骤、构建命令、产物清单、模板展示了什么、三条硬约定、四个事件接口 |

> 它**有** `src/main/cpp/CMakeLists.txt`，所以和 kirito 一样被判为含 native 插件，
> 产物 zip 里带 `lib/arm64-v8a/libexample.so`（见 [README.md](./README.md)「构建与产物」）。

---

## `boxplugin.json` 七字段完整示例

照 [`plugins/plugin-example/src/main/plugin/boxplugin.json`](../../../plugins/plugin-example/src/main/plugin/boxplugin.json)
的真实内容（逐字，仅排版成多行）：

```json
{
  "apiVersion": 1,
  "id": "example",
  "name": "Example",
  "description": "插件模板：加载自带 native 库并打印全部 PluginEvent，复制本目录即可开新插件",
  "versionCode": 1,
  "dex": "classes.dex",
  "mainClass": "com.example.plugin.Entry"
}
```

> **关于 [`doc/plugin_ai.md`](../../../doc/plugin_ai.md) 里的早期示例**：该需求文档的
> 「boxplugin.json 示例」用的是 `"name": "示例插件"`、`"description": "打印 Hello World 并加载 so"`
> （其余五字段相同），是插件系统定型前的示例值，**不是当前下发文件的内容**。以真实
> `boxplugin.json` 为准；两版字段集合与约束完全一致。另两个内置插件的 `versionCode` 已是 `2`
> （kirito / boxdebug），只有模板仍是 `1`。

### 逐字段解释与约束

| 字段 | 含义 | 约束（校验点在 `PluginManager.readDescriptor`，`PluginManager.java:377-414`） |
|---|---|---|
| `apiVersion` | 插件 API 版本 | **必须 `= 1`**。`PluginManager.API_VERSION = 1`（`PluginManager.java:39`），`if (apiVersion != API_VERSION) throw new IOException("Unsupported plugin API version: " + apiVersion)`（`PluginManager.java:389-391`）；不相等直接拒绝加载、插件被静默忽略。由 `requireInteger` 校验必须是整数（`PluginManager.java:416-422`） |
| `id` | 插件唯一标识 | **必须等于 zip 文件名**（去掉 `.zip`）：`readDescriptor` 里 `if (!expectedId.equals(id) \|\| !isValidId(id)) throw new IOException("Plugin ID must match archive filename: ...")`（`PluginManager.java:399-400`）。`isValidId` 正则 **`[A-Za-z][A-Za-z0-9_.-]*`**（`PluginManager.java:506-507`）：首字母必须英文，其余可用字母/数字/`_`/`.`/`-`，不能有中文或空格。也决定 `ext.pluginId` 与产物 `<id>.zip` |
| `name` | 显示名（UI 列表用） | 非空字符串即可（`requireString`，`PluginManager.java:424-430`），限制比 `id` 少，可用中文 |
| `description` | 描述文本 | 非空字符串（`requireString`），无格式限制 |
| `versionCode` | 插件版本号 | 整数（`requireInteger`），`versionCode < 0` 会被 `Invalid plugin metadata` 拒绝（`PluginManager.java:402-404`）；对外版本以这里为准，Gradle 的 `versionCode = 1` 只是占位 |
| `dex` | 要加载的 dex 文件名 | 字符串，必须匹配 `[A-Za-z0-9_.-]+\.dex`（`PluginManager.java:402-403`）；且 zip 里**必须真有这个 entry**，否则 `Plugin archive is missing dex file: ...`（`PluginManager.java:406-409`）。构建产物固定是 `classes.dex` |
| `mainClass` | 入口类全限定名 | 字符串，必须匹配 `[A-Za-z_$][A-Za-z0-9_$]*(\.[A-Za-z_$][A-Za-z0-9_$]*)+`（`PluginManager.java:402-404`）。宿主用 **`classLoader.loadClass(descriptor.mainClass)` 字符串反射加载**（`PluginManager.java:274`）并校验 `BlackBoxPlugin.class.isAssignableFrom(entryClass)`（`:275-276`）——**所以绝不能开混淆**，混淆掉入口类名必 `ClassNotFoundException`；`gradle/plugin-common.gradle:71-80` 已把 debug/release 的 `minifyEnabled` 钉死 `false` |

> 七个字段**全部必填**：`readDescriptor` 对缺失 / 类型不对 / 空字符串都会抛 `IOException`，
> 加载方 for 循环 `catch (Exception e)` 记日志 `Ignoring invalid plugin archive` 后跳过
> （`PluginManager.java:85-87, 285-288`）。`enabled` 不在 json 里——启用状态由文件名
> `<id>.zip` / `<id>.zip.disable` 推导（`PluginDescriptor.java:11-18`）。

---

## 如何基于它新建插件（步骤清单）

以新建 `plugin-myplugin`（id = `myplugin`）为例，照
[`plugins/plugin-example/README.md`](../../../plugins/plugin-example/README.md) 的「使用步骤」：

1. **复制整个目录**
   ```bash
   cp -r plugins/plugin-example plugins/plugin-myplugin
   ```
   连 `build.gradle` / `src/main/plugin/boxplugin.json` / `src/main/cpp/CMakeLists.txt` 一起复制。
2. **改 `settings.gradle`**：照抄 `:plugin-example` 那组，加
   `include ':plugin-myplugin'` 与
   `project(':plugin-myplugin').projectDir = new File(settingsDir, 'plugins/plugin-myplugin')`
   （`settings.gradle:18-24`）。Gradle 路径保持平铺 `project(':plugin-myplugin')`，不要写
   `:plugins:` 前缀。
3. **改 `plugins/plugin-myplugin/build.gradle` 的 `ext.pluginId`**：`'example'` → `'myplugin'`
   （决定 zip 名 `myplugin.zip` 与占位 `applicationId`）。
4. **改 `android.namespace`**、java 包目录 `src/main/java/com/example/plugin/` 与所有 `package`
   语句为你的包名（例如 `com.my.plugin`）。
5. **改 `src/main/plugin/boxplugin.json`**：`id` → `"myplugin"`、`mainClass` → 新入口全类名
   （如 `"com.my.plugin.Entry"`），顺带改 `name` / `description`。**id 必须和最终 zip 文件名一致**。
6. **有 native 代码时同步两处**：`native-lib.cpp` 的 JNI 符号
   `Java_<包名下划线化>_Entry_native_1hello` 与 `CMakeLists.txt` 的 `add_library` 名 / so 名，
   以及 `Entry.java` 里 `new File(pluginDir, "lib/arm64-v8a/libxxx.so")` 的路径。
7. **依赖只 `compileOnly`**：别把 `:Bcore:box-client` / `:Bcore:box-native` 用 `implementation`
   打进插件 dex，否则两份 `BlackBoxPlugin` 类型不匹配。公共脚本已固定
   `compileOnly`（[`gradle/plugin-common.gradle`](../../../gradle/plugin-common.gradle):105-109）。
8. **不要开混淆**：`minifyEnabled` 必须恒为 `false`（公共脚本已钉死），因为 `mainClass` 是字符串反射加载。
9. **出 zip**
   ```bash
   ./gradlew :plugin-myplugin:packagePlugin
   ```
   产物 `plugins/plugin-myplugin/build/outputs/plugin/myplugin.zip`：
   ```
   boxplugin.json
   classes.dex
   lib/arm64-v8a/libmyplugin.so     ← 有 cpp/CMakeLists.txt 时才有
   ```
10. 从宿主 App 的插件管理页导入；新导入的插件在**下一个虚拟客户端进程启动**时加载
    （`plugins/plugin-example/README.md:40`）。

> 纯 Java 新插件：删掉整个 `src/main/cpp/` 目录即可，`gradle/plugin-common.gradle:26` 的
> `hasNative` 自动为 false，跳过 native 编译与打包（见
> [02-plugin-boxdebug.md](./02-plugin-boxdebug.md)）。

---

## 硬约束 / 陷阱

- **三铁律**（详见 [README.md](./README.md)）：`compileOnly` / 不混淆 / `id == zip 文件名`；
  `apiVersion != 1` 直接拒绝加载。
- **改包名要同步四处**（`AGENTS_MEMORY.md` §2.1）：`namespace` / java 包目录 /
  `boxplugin.json` 的 `mainClass` / JNI 符号 `Java_<pkg>_Entry_<method>`。模板还多一处：
  `CMakeLists.txt` 的 `add_library` 名与 `Entry.java` 里加载的 so 文件名。
- **没有 unload**：`Entry.onLoad` 返回 `false` 会被宿主直接丢弃且不重试
  （`plugins/plugin-example/README.md:68`、`PluginManager.java:279-284`）；静态状态要幂等。
- **`onEvent` 不在主线程**（`Entry.java:21` 注释、`AGENTS_MEMORY.md` §3.6），别在里面做重活，
  要自己切线程。
- 访问访客 APK 的类必须用 `application.getClassLoader()`（`AFTER_APPLICATION_CREATE` 的
  `args[2]`），插件自己的父加载器看不到访客类。

---

## 延伸阅读

| 链接 | 内容 |
|---|---|
| [10-modules/plugins.md](../10-modules/plugins.md) | Gradle 模块视角的插件概览、三铁律、zip 产物 |
| [20-java/06-plugin-system.md](../20-java/06-plugin-system.md) | Java 侧插件 ABI、四个 `PluginEvent` 的 args 与派发点 |
| [plugins/plugin-example/src/main/plugin/boxplugin.json](../../../plugins/plugin-example/src/main/plugin/boxplugin.json) | 本插件七字段元数据（真实路径带 `src/main/`） |
| [plugins/plugin-example/README.md](../../../plugins/plugin-example/README.md) | 模板自带说明：使用步骤、构建、产物、三条硬约定、接口 |
| [gradle/plugin-common.gradle](../../../gradle/plugin-common.gradle) | `hasNative` 自动判定、compileOnly、不混淆、`packagePlugin` 注册 |
| [doc/plugin_ai.md](../../../doc/plugin_ai.md) | 插件系统需求原文与七字段规范示例 |
| [README.md](./README.md) / [01-plugin-kirito.md](./01-plugin-kirito.md) / [02-plugin-boxdebug.md](./02-plugin-boxdebug.md) | 插件总览 / 含 native 实战插件 / 纯 Java 插件 |
