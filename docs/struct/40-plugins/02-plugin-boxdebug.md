# 02 — plugin-boxdebug（调试浮窗插件，纯 Java）

> `:plugin-boxdebug` 是四个内置插件里的**纯 Java 实战范例**（另一个纯 Java 的是 `plugin-xposed`）：在访客进程里挂一个全屏调试浮窗，
> 用 DexKit 搜索类、用 LSPlant 对方法与字段下 Hook、展示调用日志，靠音量上/下键显隐。
> 它演示了「不放 native、只靠 compileOnly 引框架能力」的插件形态，也是本目录最该小心的
> **包名陷阱**所在。
>
> 插件体系总览见 [README.md](./README.md)，插件 ABI 见
> [20-java/06-plugin-system.md](../20-java/06-plugin-system.md)。路径相对仓库根，
> 行号只作定位提示，按符号名 grep 才是可靠锚点。

---

## 职责 / 定位

- **id**：`boxdebug`（见 `box-plugins/plugin-boxdebug/src/main/plugin/boxplugin.json` 的 `"id": "boxdebug"`）。
- **Gradle 路径**：`:plugin-boxdebug`（`settings.gradle:19,23` 把 `projectDir` 指向
  `box-plugins/plugin-boxdebug`，模块名仍平铺）。
- **`ext.pluginId = 'boxdebug'`**（`box-plugins/plugin-boxdebug/build.gradle:6`），`namespace = 'com.boxdebug'`
  （`build.gradle:9`）。
- **入口**：`clientEntryClass = "com.boxdebug.Entry"`（只声明 client）。
- `boxplugin.json` 的 description 原文：「全屏调试浮窗：搜索类、Hook 方法与字段、查看调用日志；
  音量+显示，音量-隐藏」。

### 运行链路（基于真实源码）

```
PluginEvent.AFTER_APPLICATION_CREATE（args[2] = guest Application）
   └─ Entry.onEvent → DebugSession.install(application, pluginDir)        Entry.java:29-42
        └─ 单例 DebugSession（每访客进程只装一次，install 双重检查）      DebugSession.java:51-70
             ├─ Storage(pluginDir)              关注类跨进程状态（boxdebug-state.json）
             ├─ HookRegistry(application)       LSPlant 下 Hook、记录调用、投递主线程
             ├─ ClassSearch(application)        DexKit 按类名精确查找并列出方法/字段
             ├─ DebugOverlay(application,...)  全屏浮窗（TYPE_APPLICATION_OVERLAY 优先）
             └─ VolumeKeyWatcher(...)          音量上 show() / 音量下 hide()
```

- `Entry.onLoad(PluginApi api)` 只保存 `api.getPluginDir()` 并打日志、返回 `true`，
  **不加载任何 so**——纯 Java 插件没有 native 初始化。
- `DebugSession` 用 `pluginDir` 作为状态目录（为空则退到 `application.getFilesDir()/boxdebug`），
  构造 `Storage` / `HookRegistry` / `ClassSearch` / `DebugOverlay` / `VolumeKeyWatcher` 并
  `volumeKeyWatcher.start()`（`DebugSession.java:23-49`）。

### 采集 / 展示的运行时信息

| 能力 | 实现 | 职责 |
|---|---|---|
| 全屏浮窗 | `floating/DebugOverlay.java`（`DebugOverlay.java:27-45`） | 优先 `TYPE_APPLICATION_OVERLAY`，无权限时退回当前 Activity 的 content 容器；铺满可点、触摸不穿透 |
| 音量键显隐 | `floating/VolumeKeyWatcher.java`（`VolumeKeyWatcher.java:20-35`） | 首选 hook `Activity.dispatchKeyEvent(KeyEvent)` 精确区分上下键，另监听 `android.media.VOLUME_CHANGED_ACTION` 兜底；`onVolumeUp` → `overlay.show()`，`onVolumeDown` → `overlay.hide()`（`DebugSession.java:36-47`） |
| 类 / 方法 / 字段搜索 | `core/ClassSearch.java`（`ClassSearch.java:22-39`） | 用 DexKit 按完整类名精确查找类、列出声明的方法与字段；`EXCLUDED_PREFIXES` 排除 `android.` / `java.` / `kotlin.` 等系统包 |
| 方法 Hook 与调用日志 | `core/HookRegistry.java`（`HookRegistry.java:65-109`） | `hook(MethodData)` 用 `LSPlantHook.hookMethod` / `hookConstructor` 下 Hook，回调里 `record.addCall(args)` 并 `handle.invokeOriginal(...)`；`<clinit>` 不支持（`HookRegistry.java:69-70`），`unhook` 用 `HookHandle.unhook()`（`HookRegistry.java:111-126`） |
| 调用记录 | `core/HookRecord.java`（`HookRecord.java:12-116`） | 每方法保留最近 `MAX_CALLS = 200` 次调用（`HookRecord.java:14, 53-58`），记录参数文本、堆栈、线程名、时间（`CallEntry`）；`buildStack()` 过滤自身栈帧 |
| 状态持久化 | `core/Storage.java`（`Storage.java:21-39`） | 关注类等轻量状态写到 `pluginDir/boxdebug-state.json`；Hook 本身不持久化 |
| UI 层 | `layout/DebugPanel.java` + `Screen` / `ScreenHost` / `SearchScreen` / `FavoritesScreen` / `LogsScreen` / `SettingsScreen` / `InfoSheet` / `DetailSheet` / `NavIconView` / `Ui.java` | 搜索、收藏、日志、设置、详情等屏幕与浮窗容器 |
| 格式化辅助 | `core/TypeNames.java` / `ArgsFormatter.java` / `CallEntry.java` | 参数与类型名格式化、调用条目实体 |

> 和 kirito 一样，boxdebug 的 Hook 能力**不是宿主 API 给的**，而是插件自己用
> `xin.micro.blackbox.lsplant.LSPlantHook` 与 `xin.micro.blackbox.dexkit.DexKitCompat`
> （`compileOnly` 引 `:Bcore:box-client` / `:Bcore:box-native`）——见
> [README.md](./README.md)「插件能做什么 / 不能做什么」。

---

## 源码结构表

全部在 `box-plugins/plugin-boxdebug/src/main/` 下（表中路径相对该目录，**无 `cpp/` 目录**；
`boxplugin.json` 的完整路径即 `box-plugins/plugin-boxdebug/src/main/plugin/boxplugin.json`）：

| 文件 / 目录 | 职责 |
|---|---|
| `java/com/boxdebug/Entry.java` | 入口 `implements BlackBoxPlugin`；`onLoad(PluginApi)` 存 `pluginDir`，`onEvent` 只在 `AFTER_APPLICATION_CREATE` 调 `DebugSession.install` |
| `java/com/boxdebug/DebugSession.java` | 每进程单例，组装 Storage / HookRegistry / ClassSearch / DebugOverlay / VolumeKeyWatcher |
| `java/com/boxdebug/core/*` | `HookRecord`（调用记录 + 自身栈帧过滤）、`HookRegistry`（LSPlant hook 注册表 + 主线程投递）、`ClassSearch`（DexKit 找类/方法/字段）、`Storage`（关注类状态）、`CallEntry`、`ArgsFormatter`、`TypeNames` |
| `java/com/boxdebug/floating/*` | `DebugOverlay`（全屏浮窗）、`VolumeKeyWatcher`（音量键 / 广播监听） |
| `java/com/boxdebug/layout/*` | `DebugPanel`、`Screen` / `ScreenHost`、`SearchScreen` / `FavoritesScreen` / `LogsScreen` / `SettingsScreen`、`InfoSheet` / `DetailSheet`、`NavIconView`、`Ui` |
| `plugin/boxplugin.json` | 元数据：`apiVersion=2`、`id="boxdebug"`、`versionCode=3`、`clientEntryClass="com.boxdebug.Entry"`（无 `mainEntryClass` / `serviceEntryClass`） |
| `AndroidManifest.xml` | 占位清单（不参与运行，打包只取 `classes.dex`） |
| `build.gradle` | `ext.pluginId = 'boxdebug'`、`namespace = 'com.boxdebug'` + `apply from: box-plugins/gradle/plugin-common.gradle`；注释明确「没有 `src/main/cpp`，自动跳过 native 编译与打包」（`build.gradle:12-14`） |

---

## 它是「纯 Java 插件」的范例

判定靠**有没有 `src/main/cpp/CMakeLists.txt`**（`box-plugins/gradle/plugin-common.gradle:26` 的 `hasNative`）：

```
boxdebug 没有 src/main/cpp/ 目录，更没有 CMakeLists.txt
   → hasNative = false
   → 不配 android.externalNativeBuild / cmake / cppFlags / Dobby 开关（:47-68, :87-94 整段跳过）
   → registerPluginPackageTask(includeNativeLibraries: false)（:113-116）
   → package-plugin.gradle:71-79 的 if (includeNativeLibraries) 不成立
   → zip 里没有 lib/ 目录
```

`./gradlew :plugin-boxdebug:packagePlugin` 产物：
`box-plugins/plugin-boxdebug/build/outputs/plugin/boxdebug.zip`，内容只有：

```
boxplugin.json
classes.dex
```

对比：kirito / example 因为存在 `src/main/cpp/CMakeLists.txt`，zip 里多
`lib/arm64-v8a/*.so`。**想做纯 Java 插件就别在 `src/main/` 下放 `cpp/CMakeLists.txt`**——
公共脚本没有任何「手动关 native」的开关。

---

## 陷阱：包名 `com.boxdebug` 是刻意不能改的

> 这是本插件最容易踩、且踩了**不报错、只悄悄出错**的坑，务必写进设计记忆。

`core/HookRecord.java` 的 `buildStack()` 要把浮窗自己的调用从调用堆栈里滤掉，
否则「浮窗为了显示日志而触发的调用」会被记进日志，形成自噪：

```java
// box-plugins/plugin-boxdebug/src/main/java/com/boxdebug/core/HookRecord.java:96-115
private static String buildStack() {
    StackTraceElement[] frames = Thread.currentThread().getStackTrace();
    ...
    for (StackTraceElement frame : frames) {
        String frameClass = frame.getClassName();
        if (frameClass.startsWith("com.boxdebug.")                       // ← 关键：Hard-coded 包名前缀
                || frameClass.startsWith("xin.micro.blackbox.lsplant.")
                || frameClass.startsWith("java.lang.Thread")
                || frameClass.startsWith("java.lang.reflect.")) {
            continue;                                                    // 过滤自身栈帧
        }
        builder.append("\tat ").append(frame).append('\n');
        ...
    }
}
```

- `HookRecord.java:102` 的 `frameClass.startsWith("com.boxdebug.")` 是**写死的包名前缀**。
- 重构插件时「顺手把包名 / `namespace` 改成更体面的名字」会让这行过滤**永远命不中**，
  浮窗把自己的调用也记进日志——**静默劣化，没有异常、没有崩溃、没有日志报错**。
- 因此 `box-plugins/plugin-boxdebug/build.gradle:9` 的 `namespace = 'com.boxdebug'` 与
  `src/main/java/com/boxdebug/` 目录在 0.8.12-W 插件目录重构里**故意保持不动**
  （`AGENTS_MEMORY.md` §5.5-10 原文：「`plugin-boxdebug` 的 java 包名 `com.boxdebug` 故意没改 ——
  `core/HookRecord.java:102` 用 `frameClass.startsWith("com.boxdebug.")` 过滤自身栈帧，
  改包名会静默让浮窗把自己的调用也记进日志」）。
- **若确实要改包名，必须同步改 `HookRecord.buildStack()` 里的字面量**（更稳妥的做法是改成
  基于 `HookRecord.class.getPackage().getName()` 之类不写死前缀的判据）；只要改一处忘了另一处，
  调用日志就会被自身栈帧污染。`AGENTS_MEMORY.md` §2.1 的「改包名要同步四处」清单
  （`namespace` / java 包目录 / `boxplugin.json` 的 `clientEntryClass` / JNI 符号）对纯 Java 插件
  还少算这一处——**这里是第 5 处**。

> 顺带：`buildStack()` 还过滤 `xin.micro.blackbox.lsplant.`、`java.lang.Thread`、
> `java.lang.reflect.` 前缀（`HookRecord.java:103-105`），以及最多取 60 帧
> （`HookRecord.java:110-112`），无可用帧时返回 `(无可用堆栈)`。

---

## 硬约束 / 陷阱（其余）

- 三铁律与 `API_VERSION = 2` 硬校验见 [README.md](./README.md)：`compileOnly` / 不混淆 /
  `id == zip 文件名`。boxdebug 同样适用，且因为无 native，改包名时**没有 JNI 符号**要同步
  （但有上面那条 `buildStack` 字面量要同步）。
- **没有 unload**：`DebugSession.instance` 是进程内单例、`install()` 双重检查只装一次
  （`DebugSession.java:51-70`）；插件被禁用后已在运行的进程不会卸载，静态状态要自己幂等。
- **`onEvent` 不在主线程**：`Entry.onEvent` 只在 `AFTER_APPLICATION_CREATE` 分支做事，
  `HookRegistry` 用 `new Handler(Looper.getMainLooper())` 把 `onHooksChanged` / `onCallAdded`
  投递到主线程（`HookRegistry.java:35, 128-150`），`DebugOverlay` 同样用 `mainHandler`
  （`DebugOverlay.java:38`）——插件自己负责线程切换。
- 访问访客 APK 的类必须用 `application.getClassLoader()`（`ClassSearch` / `HookRegistry`
  都以此为参数，`DebugSession.java:33-34`），插件自己的父加载器看不到访客类。

---

## 延伸阅读

| 链接 | 内容 |
|---|---|
| [20-java/06-plugin-system.md](../20-java/06-plugin-system.md) | Java 侧插件 ABI、`AFTER_APPLICATION_CREATE` args 约定、`BClient` 事件派发点 |
| [box-plugins/plugin-boxdebug/src/main/plugin/boxplugin.json](../../../box-plugins/plugin-boxdebug/src/main/plugin/boxplugin.json) | 本插件七字段元数据（真实路径带 `src/main/`） |
| [box-plugins/gradle/plugin-common.gradle](../../../box-plugins/gradle/plugin-common.gradle) | `hasNative` 自动判定、compileOnly、不混淆 |
| [AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md) | §3.6 插件系统 / §5.5-10 插件目录重构与 `com.boxdebug` 包名陷阱 |
| [README.md](./README.md) / [01-plugin-kirito.md](./01-plugin-kirito.md) / [03-plugin-example.md](./03-plugin-example.md) | 插件总览 / 含 native 插件 / 模板插件 |
