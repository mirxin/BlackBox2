# 01 — plugin-kirito（QQ 检测修补，含 native 的实战插件）

> `:plugin-kirito` 是四个内置插件里**最完整、含 native 的实战范例**：Java 侧用 LSPlant 伪装
> BlackBox 动态代理的类名、用 DexKit 兜底定位被混淆的腾讯系方法/字段，native 侧用 Dobby 做
> inline hook。它演示了「插件自己引三方/框架能力下 hook」的完整链路。
>
> 插件体系总览见 [README.md](./README.md)，插件 ABI 见
> [20-java/06-plugin-system.md](../20-java/06-plugin-system.md)。路径相对仓库根，
> 行号只作定位提示，按符号名 grep 才是可靠锚点。

---

## 职责 / 定位

- **id**：`kirito`（见 `box-plugins/plugin-kirito/src/main/plugin/boxplugin.json` 的 `"id": "kirito"`）。
- **Gradle 路径**：`:plugin-kirito`（`settings.gradle:18,22` 把 `projectDir` 指向
  `box-plugins/plugin-kirito`，模块名仍平铺）。
- **`ext.pluginId = 'kirito'`**（`box-plugins/plugin-kirito/build.gradle:7`），决定 zip 名 `kirito.zip`
  与占位 `applicationId`。
- **入口**：`clientEntryClass = "com.kirito.plugin.Entry"`（**只声明 client**，主进程与服务进程
  都不加载它），`namespace = 'com.kirito.plugin'`。
- 目标：修补 QQ / 腾讯系对「虚拟化、注入、动态代理」的检测。`boxplugin.json` 的 description 原文为
  「QQ 相关的检测修补：类名兼容、腾讯系方法/字段 hook（含 DexKit 兜底定位）」。

> 注意：**不要臆造具体修补了哪些 QQ 检测方法**。当前源码里真正落地的是
> `Class.getName` 系列伪装（`ClassNameCompat`）与一个 Dobby 自演示；
> `Entry.onEvent` 里 `AFTER_APPLICATION_CREATE` 分支只有 `if (args[0] == "com.tencent.mobileqq") {}`
> 空块与注释（`Entry.java:35-46`），`ObjectCompat.install()` 在 `Entry.java:22` 被注释掉，
> `TencentCompat` 只在注释里被提到、源码树中并不存在。文档只写源码里确实看到的东西。

---

## 源码结构表

全部在 `box-plugins/plugin-kirito/src/main/` 下（表中路径相对该目录，`java/` / `cpp/` / `plugin/`
三者同级；`boxplugin.json` 的完整路径即 `box-plugins/plugin-kirito/src/main/plugin/boxplugin.json`）：

| 文件 | 职责 |
|---|---|
| `java/com/kirito/plugin/Entry.java` | 入口 `implements BlackBoxPlugin`。`onLoad(PluginApi)` 里 `System.load(new File(api.getPluginDir(), "lib/arm64-v8a/libkirito.so"))`、调 `native_hello()` 打日志、`ClassNameCompat.install()`，`ObjectCompat.install()` 被注释；整个 `onLoad` 包 try/catch(Throwable) → 失败 `return false`。**`onEvent` 只处理 `AFTER_APPLICATION_CREATE`**（拿 `args[2]` 的访客 `Application` 打日志），不再有 `ON_PREPARE_PROXY` 分支 |
| `java/com/kirito/plugin/ClassNameCompat.java` | **核心**。用 `LSPlantHook.hookMethod` hook `Class.getName` / `getTypeName` / `getCanonicalName` / `getSimpleName` / `toString`，把登记过的动态代理类的名字伪装成被替换的真实类名（`PROXY_NAMES` Map + `spoof`）。⚠️ `register(Class, Class)` / `register(Class, String)` 现在**没有任何调用方**（原唯一调用点 `ON_PREPARE_PROXY` 事件已删除），`PROXY_NAMES` 运行时为空，伪装逻辑实际是空转 |
| `java/com/kirito/plugin/ObjectCompat.java` | 备用（当前未启用）：hook `Object.getClass` / `Object.toString`，用 `ThreadLocal` 防递归。原先「遇 `BinderProxy` 返回其 `getBase()` 的真实 Class / toString」的分支已删除（`BinderProxy` 类不存在了），源码里留了说明注释 |
| `java/com/kirito/plugin/DexKitScanner.java` | DexKit bridge 与查询解析通用工具：`findMethods(Application, FindMethod)` 用访客 `ClassLoader` 把 `MethodData` 解析成反射 `Method`（`DexKitScanner.java:38-68`）；`bridge(...)` 按 APK 路径缓存 `DexKitBridge`（`DexKitScanner.java:79-93`），`release()` 关 bridge（`DexKitScanner.java:71-77`） |
| `cpp/CMakeLists.txt` | `project(kirito_plugin)`；`get_filename_component(DOBBY_SOURCE_DIR ".../Bcore/box-native/Dobby-latest" ABSOLUTE)` + `add_subdirectory`（`CMakeLists.txt:9-12`）；`add_library(kirito SHARED native-lib.cpp)`、链 `dobby` 与 `log`（`CMakeLists.txt:14-17`） |
| `cpp/native-lib.cpp` | JNI 入口 `Java_com_kirito_plugin_Entry_native_1hello`（`native-lib.cpp:49-60`）：`install_greeting_hook()` 用 `DobbyHook` 把自身 `plugin_greeting()` 替换为 `hooked_greeting()`，再用 `volatile` 函数指针调用验证 hook 生效；这是**自包含演示**，不是 hook QQ 的函数 |
| `cpp/lib/dobby.h` | Dobby 内联 hook 头文件（自带副本），声明 `DobbyCodePatch`、`dobby_dummy_func_t` 等（`dobby.h:28-31`） |
| `cpp/lib/DobbyHookHelper.h` / `DobbyHookHelper.cpp` | 带内存页权限管理的 DobbyHook 封装：`MakeMemoryRWX` / `RestoreMemoryRX` / `DobbyHookWithProtect` / `DobbyHookWithProtectAndRestore`（`DobbyHookHelper.cpp:27-145`），用 `mprotect` 把目标页改 RWX 再下 hook |
| `cpp/lib/symbol_finder.h` / `symbol_finder.cpp` | `SymbolFinder` 类：从 `/proc/self/maps` 找 so 基址、mmap 解析 ELF 节头，用 GNU hash / ELF hash / 线性缓存三种方式 `FindSymbol(symbol_name)` 返回符号偏移（`symbol_finder.cpp:285-322, 191-281`） |
| `cpp/lib/example.cpp` | 独立示例（未被 CMakeLists 编译）：`onLibraryLoad` constructor 起线程，`get_libclient_base("libsensorservice.so")` + `SymbolFinder.FindSymbol(...)` 定位 `convertToSensorEvent` 并 `DobbyHookWithProtect` 替换（`example.cpp:104-151`） |
| `cpp/lib/side_log.h` | `SideLog` 单例后台线程异步日志（`SIDE_LOGI` 宏），供 `example.cpp` 用（`side_log.h:14-120`） |
| `plugin/boxplugin.json` | 元数据：`apiVersion=2`、`id="kirito"`、`versionCode=3`、`clientEntryClass="com.kirito.plugin.Entry"`（无 `mainEntryClass` / `serviceEntryClass`） |
| `AndroidManifest.xml` | 占位清单（`android:hasCode="true"` + `android:label="Kirito"`），不参与运行，打包只取 `classes.dex` |

> Dobby 源目录的相对层级容易数错：`box-plugins/plugin-kirito/src/main/cpp/CMakeLists.txt:10` 用
> `../../../../../Bcore/box-native/Dobby-latest`（从 `src/main/cpp` 上溯 **5 级**才到仓库根：
> `cpp` → `main` → `src` → `plugin-kirito` → `plugins` → 根），而
> `box-plugins/plugin-example/src/main/cpp/CMakeLists.txt:8` 注释里的示例写的是 4 级
> `../../../../`（该段是注释、未参与编译）。照抄时按真实目录层级数清楚，别照注释里的层数。

---

## 职责机制（基于真实源码）

### 1. 类名伪装（Java / LSPlant）

```
（历史）ON_PREPARE_PROXY 事件（args[0]=代理 Class, args[1]=真实 Class）
   └─ Entry.onEvent → ClassNameCompat.register(proxyClass, originalClass)
        ↑ 事件枚举已随 ClassInvocationStub / BinderInvocationStubX 删除，这条链现在是断的
        └─ PROXY_NAMES.put(proxyClass, originalClass.getName())            ClassNameCompat.java:36-67
Class.getName / getTypeName / getCanonicalName / getSimpleName / toString 被 ClassNameCompat.install()
  hook（LSPlantHook.hookMethod + HookCallback.onHooked）                     ClassNameCompat.java:69-110
   └─ spoof(receiver, kind) 查 PROXY_NAMES，命中则返回伪装字符串，
      否则 handle.invokeOriginal(receiver, args)                            ClassNameCompat.java:97-103, 112-138
```

> **现状**：`ClassNameCompat.install()` 仍然会 hook 那五个 `Class` 方法（本身无害），但
> `PROXY_NAMES` 永远为空 —— 全量 native binder 迁移后项目里不再有 `java.lang.reflect.Proxy`
> 生成的 `$ProxyN` 类，也就没有「需要伪装成真实类名」的对象。`register()` 保留是因为
> 未来若有别的插件场景要用，可以自己调；框架不会替它登记。

目的：让 BlackBox 生成的动态代理类「看起来」仍属于系统原本的类，避免访客通过 `getClass().getName()`
发现 `xin.micro.blackbox...$ProxyN` 而判定被注入。

### 2. DexKit 兜底定位（Java）

`DexKitScanner` 通过 `xin.micro.blackbox.dexkit.DexKitCompat`（编译期由 `:Bcore:box-native` 提供）
创建/缓存 `DexKitBridge`，把 `FindMethod` 查询命中的 `MethodData` 用
`guestApplication.getClassLoader()` 解析成可 hook 的 `Method`（`DexKitScanner.java:38-68`）。
`Entry.java:35-46` 的注释说明设计意图：当腾讯系类名被混淆时借 DexKit 解析访客 APK 兜底定位，
因此把整个 guest `Application` 传下去（当前分支代码尚未接完，是空块）。

### 3. Dobby inline hook（native）

`native-lib.cpp` 的演示链路：`Entry.onLoad` → `System.load("libkirito.so")` →
`native_hello()` → `install_greeting_hook()` → `DobbyHook(plugin_greeting, hooked_greeting, &orig_greeting)`
（`native-lib.cpp:27-46`）→ 用 `volatile` 函数指针调 `plugin_greeting` 验证返回
`"Hello World through Dobby"`（`native-lib.cpp:54-55`）。`cpp/lib/` 下的
`DobbyHookHelper` / `symbol_finder` / `example.cpp` 提供了「按符号名定位 + 改页权限 + inline hook」
的可复用组件，但 `CMakeLists.txt:14` 只把 `native-lib.cpp` 编进 `libkirito.so`，
`example.cpp` 等 lib 文件当前未参与编译。

---

## 它是「含 native 插件」的范例

判定完全自动，没有任何开关：

```
box-plugins/gradle/plugin-common.gradle:26
   def hasNative = project.file('src/main/cpp/CMakeLists.txt').isFile()
        │
        ├─ true（kirito / example）→ android.externalNativeBuild.cmake（:47-68, :87-94）
        │    配置 Dobby 参数 cppFlags '-std=c++17' 与 -DDOBBY_GENERATE_SHARED=ON 等
        │    packagingOptions.jniLibs.pickFirsts.add('**/libc++_shared.so')（:96-102）
        │    registerPluginPackageTask(includeNativeLibraries: true)（:113-116）
        │         → package-plugin.gradle:71-79 把 lib/arm64-v8a/ 下 .so 全搬进 zip
        │
        └─ false（boxdebug）→ 跳过 native，zip 只有 boxplugin.json + classes.dex
```

`./gradlew :plugin-kirito:packagePlugin` 产物：
`box-plugins/plugin-kirito/build/outputs/plugin/kirito.zip`，含
`boxplugin.json` + `classes.dex` + `lib/arm64-v8a/libkirito.so`（+ `libc++_shared.so`）。

---

## `DexKitCompat` 与 `LSPlant` 的使用边界（重要）

| 能力 | 插件里 | 主项目里 |
|---|---|---|
| LSPlant（`xin.micro.blackbox.lsplant.*`，来自 `:Bcore:lib-lsplant`） | **允许、且专门给插件用**：`ClassNameCompat` / `ObjectCompat` 用 `LSPlantHook.hookMethod`；boxdebug 的 `HookRegistry` / `VolumeKeyWatcher` 也用 | **禁止**。`DEVELOPER.md:9-10`「lsplant 是供插件使用的」，`AGENTS_MEMORY.md:73-75`「lsplant 只给插件用，主项目内禁止使用」；`Bcore/lib-lsplant/` 是「LSPlant 依赖封装（仅供插件使用）」 |
| DexKit（`org.luckypray.dexkit` / `xin.micro.blackbox.dexkit.DexKitCompat`） | **允许、且按需用**：`DexKitScanner` / boxdebug `ClassSearch` 用 `DexKitCompat.createForApplication(...)` 扫描访客 APK | `box-native` 以 `api dexkit:2.2.0` 暴露编译期依赖（见 [10-modules/README.md](../10-modules/README.md) 依赖总表）；`AGENTS_MEMORY.md:474-475` 提醒 `System.loadLibrary("dexkit")` 必须显式调、bridge 很贵要按需开/用完关/结果缓存 |

> 一句话：**主项目（`:Bcore:box-client` / `:app` 等）的 hook 走既有 Hook 框架，不许直接用 lsplant；
> 插件因为只能拿到事件回调， hook 必须自己用 lsplant / Dobby / DexKit。**
> 插件通过 `compileOnly` 引 `:Bcore:box-client` / `:Bcore:box-native` 获得这些类的编译期可见性，
> 运行期由宿主进程提供，绝不能 `implementation` 打进插件 dex（见 [README.md](./README.md) 三铁律）。

---

## 该插件引用的三方 / 框架能力

| 能力 | 来源 / 落点 | 用途 |
|---|---|---|
| DexKit 扫描 | `org.luckypray.dexkit.DexKitBridge` / `FindMethod` / `MethodData` + `xin.micro.blackbox.dexkit.DexKitCompat`（`DexKitScanner.java:6-16`） | 被混淆类名的方法兜底定位；按 APK 缓存 bridge、用 guest ClassLoader 解析反射 Method |
| Dobby inline hook | 自带 `cpp/lib/dobby.h` + CMake `add_subdirectory(Bcore/box-native/Dobby-latest)`；`DobbyHook` / `DobbyDestroy` / `DobbyCodePatch`（`native-lib.cpp:32-35`、`DobbyHookHelper.cpp:90`、dobby.h:31`） | native 层 inline hook；`DobbyHookWithProtect` 封装 mprotect 改页权限 |
| 符号查找 | `SymbolFinder` 类（`cpp/lib/symbol_finder.{h,cpp}`），GNU/ELF hash + `.symtab` 线性缓存 | 在目标 so 里按符号名（含 C++ mangled name）找函数偏移，供 Dobby 定位地址 |
| LSPlant（Java hook） | `xin.micro.blackbox.lsplant.{LSPlantHook, HookCallback, HookHandle}`（`ClassNameCompat.java:11-13`、`ObjectCompat.java:8-10`） | hook `Class`/`Object` 的取类名方法，做代理类名伪装 |
| 异步日志 / 页权限辅助 | `SideLog`（`side_log.h`）、`MakeMemoryRWX` / `RestoreMemoryRX`（`DobbyHookHelper.cpp`） | native 侧日志与 hook 前后的内存页保护 |

---

## 硬约束 / 陷阱

- **不要臆造 QQ 检测修补的具体行为**：`Entry.onEvent` 的腾讯包名分支是空块、`ObjectCompat.install()`
  被注释、`TencentCompat` 不存在于源码树。当前落地的是 `ClassNameCompat` 的 LSPlant 类名伪装
  与 Dobby 自演示。
- **`src/main/cpp/CMakeLists.txt` 存在即触发 native 打包**：想做纯 Java 插件就别放这个文件
  （见 [02-plugin-boxdebug.md](./02-plugin-boxdebug.md)）。
- **改包名要同步四处**：`namespace` / java 包目录 / `boxplugin.json` 的 `clientEntryClass` /
  JNI 符号 `Java_<pkg>_Entry_native_1hello`（`AGENTS_MEMORY.md` §2.1）。kirito 重构时从占位的
  `com.example.plugin` 改成 `com.kirito.plugin`，JNI 符号随之改为
  `Java_com_kirito_plugin_Entry_native_1hello`（`native-lib.cpp:50`），库名 `libkirito.so`。
- **三铁律与 API_VERSION=2 硬校验**见 [README.md](./README.md)：`compileOnly` / 不混淆 /
  `id == zip 文件名`；`apiVersion != 2` 直接拒绝加载。
- **Dobby 改页权限不还原**：`AGENTS_MEMORY.md` §5.5-4.1 记过 `DobbyCodePatch` 把目标页强制改成
  r-x 且不还原；`DobbyHookHelper` 的 `DobbyHookWithProtectAndRestore` 才会在 hook 后恢复 RX
  （`DobbyHookHelper.cpp:111-145`）。

---

## 延伸阅读

| 链接 | 内容 |
|---|---|
| [30-native/02-hook-backend.md](../30-native/02-hook-backend.md) | Native hook 后端（Dobby / ShadowHook / ByteHook）与页权限处理 |
| [20-java/06-plugin-system.md](../20-java/06-plugin-system.md) | Java 侧插件 ABI、六个事件与 args 约定 |
| [box-plugins/plugin-kirito/src/main/plugin/boxplugin.json](../../../box-plugins/plugin-kirito/src/main/plugin/boxplugin.json) | 本插件七字段元数据（真实路径带 `src/main/`） |
| [box-plugins/gradle/plugin-common.gradle](../../../box-plugins/gradle/plugin-common.gradle) | `hasNative` 自动判定、Dobby CMake 参数、compileOnly、不混淆 |
| [box-plugins/gradle/package-plugin.gradle](../../../box-plugins/gradle/package-plugin.gradle) | `includeNativeLibraries` 时把 `lib/arm64-v8a/` 搬进 zip |
| [AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md) | §3.6 插件系统、§5.5-10 插件目录重构、§4.2 hook 后端 |
| [README.md](./README.md) / [02-plugin-boxdebug.md](./02-plugin-boxdebug.md) / [03-plugin-example.md](./03-plugin-example.md) | 插件总览 / 纯 Java 插件 / 模板插件 |
