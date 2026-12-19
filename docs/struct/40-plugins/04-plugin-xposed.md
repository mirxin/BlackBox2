# 04 — plugin-xposed（Xposed 支持插件）

> `:plugin-xposed` 是「**Xposed 支持从核心模块降级成一个普通插件**」的成果：
> 框架实现、模块加载器、配置管理、模块侧 `de.robv.android.xposed.*` API、管理界面，
> 全部装在一个 zip 里，通过 `PluginApi` 与宿主 ABI 打交道。
>
> 它是**唯一同时使用两个入口**的实战插件：`clientEntryClass` 在虚拟应用进程装模块，
> `mainEntryClass` 在主进程注册管理界面。
>
> 插件体系总览见 [README.md](./README.md)。路径相对仓库根，按符号名 grep 才是可靠锚点。

---

## 职责 / 定位

- **id**：`xposed`（`box-plugins/plugin-xposed/src/main/plugin/boxplugin.json`）。
- **Gradle 路径**：`:plugin-xposed`（`settings.gradle` 把 `projectDir` 指向 `box-plugins/plugin-xposed`）。
- **`ext.pluginId = 'xposed'`**，`namespace = 'com.blackbox.plugin.xposed'`。
- **入口**：`clientEntryClass = "com.blackbox.plugin.xposed.ClientEntry"`、
  `mainEntryClass = "com.blackbox.plugin.xposed.MainEntry"`，**没有** `serviceEntryClass`
  （`:black` 里不需要装模块）。
- **native 只有一个库** `libxposed.so`（`src/main/cpp/check_jni.c`），唯一职责是
  **关掉本进程的 ART CheckJNI**（见下文「CheckJNI」）。方法 hook 仍然走宿主
  `box-native` 的 LSPlant（`compileOnly` 引 `project(':Bcore:box-native')`），
  插件不引 Dobby、不引 lsplant。

### CheckJNI：模块 native 代码的致命杀手

宿主 APK 是 debuggable 包，AMS 的 `ProcessList` 因此给进程 runtimeFlags 加上
`Zygote.DEBUG_ENABLE_CHECKJNI`，访客进程一启动就带着 `-Xcheck:jni`。而 Xposed 模块的
native 代码普遍不是 CheckJNI-clean 的 —— 真机踩到的是 VHax（`libsdhbd.so`）在
`handleLoadPackage` 里用 `CallVoidMethod` 调 `Throwable.initCause`（声明返回
`Throwable`）：

```
JNI DETECTED ERROR IN APPLICATION: the return type of CallVoidMethodV does not match
java.lang.Throwable java.lang.Throwable.initCause(java.lang.Throwable)
    in call to CallVoidMethodV
    from void dev.debugger.VHax.XposedInit.handleLoadPackage(...)
→ Fatal signal 6 (SIGABRT)
```

abort 在 ART 的 `CheckMethodAndSig`，也就是**进入 Java 之前**，`XposedSupport` 那圈
`try/catch (Throwable)` 接不住，整个访客进程直接死。

- `CheckJniSupport.disable(pluginDir)` 在 `ClientEntry.onLoad` 里调用（早于任何模块
  入口），加载 `lib/arm64-v8a/libxposed.so` 并调
  `art::JavaVMExt::SetCheckJniEnabled(false)`（符号 `_ZN3art9JavaVMExt18SetCheckJniEnabledEb`）。
  这条路会把线程表里**每个线程**的函数表一起换掉，模块自己起的线程也覆盖。
  `JavaVMExt` 单继承 `JavaVM` 且 `JavaVM` 只有 `functions` 一个成员，所以
  `GetJavaVM()` 拿到的指针可直接当 `JavaVMExt*` 用。
- **符号解析用 xDL**（`Bcore/box-native/xDL`，MIT，vendored；桥接层
  `common/xdl-bridge.c`，文档见 [30-native/09-xdl.md](../30-native/09-xdl.md)）。
  前两版都失败，别再走：
  1. `dlopen("libart.so") + dlsym` —— libart 在 APEX，linker 按
     classloader-namespace 拒绝（`W linker: ... is not accessible for the
     namespace: [name="clns-10", ...]`）；
  2. 自己从内存解析 `.dynsym` —— ART 用 hidden visibility，这些 C++ 内部符号不在
     `.dynsym`，而在 `.symtab` / `.gnu_debugdata`，那两处只在**磁盘文件**里
     （`e_shoff` 指向文件尾部，那些页不属于任何 `PT_LOAD`，按内存读就是 SIGSEGV）。
  xDL 内部 `xdl_sym` 查 `.dynsym`、`xdl_dsym` 查 `.symtab` + `.gnu_debugdata`，
  按需 mmap 文件、必要时解 xz —— 这套逻辑不要手写。
- **xDL 必须编进 `libxposed.so` 自己**，不能指望从宿主 `libvmcore.so` 解析 `xdl_*`：
  插件是 `System.load(绝对路径)` 加载的，linker 给它建**独立命名空间**
  （`clns-10`，`default_library_paths` 只有插件目录），宿主的库不在里面。做法同
  `plugin-kirito` 直接编入 `Dobby-latest`（路径深度也是 5 层：
  `../../../../../Bcore/box-native/xDL`）。
- xDL 的 `xdl_lzma.c` 在**运行期**从 `/system/lib64/liblzma.so` 取符号，所以插件
  **不需要** `find_package(xz)` 也不需要 xz prefab 包。
- 兜底：`SetCheckJniEnabled` 解析不到时，用 `art::GetJniNativeInterface()`
  （`_ZN3art21GetJniNativeInterfaceEv`）换掉当前线程 `env` 的函数表（只当前线程）。
- 两条都失败只记 ERROR + `XposedSupport` 里一条 `[loader]` 警告，**不阻止加载** ——
  Xposed 是可选能力。
- 这恢复的是真实环境的样子：CheckJNI 只对 debuggable 应用打开，正常发布的应用进程
  没有它；虚拟化只是把宿主的 debuggable 属性传染给了访客。

### 资源 API（`android.content.res.*`）

模块按 api82 编译时，`XModuleResources` / `XResources` / `XResForwarder` /
`AndroidAppHelper` 这几个类的全限定名是**固定 ABI**，但它们不在 boot classpath 里
（是 Xposed 提供的，不是 Android 的），而模块的父加载器只放行框架前缀、其余全交给
BootClassLoader —— 于是模块一 import 就是 `NoClassDefFoundError`，**整个
`handleLoadPackage` 直接失败、一个 hook 都挂不上**。真机踩到的 VHax：

```
NoClassDefFoundError: Didn't find class "android.content.res.XModuleResources"
  at dev.debugger.VHax.XposedInit.handleLoadPackage(Native Method)
  → [vhax_1.0.23][loader] 已装载但未生效：入口跑完了却没有注册任何 hook
```

**落点两处，缺一不可**：

1. **`XposedFrameworkParentLoader.FRAMEWORK_PREFIXES`** 里加这 4 个精确类名
   （`android.content.res.XModuleResources` / `XResources` / `XResForwarder` /
   `android.app.AndroidAppHelper`）。`isFrameworkClass` 因此要区分两种条目：
   以 `.` 结尾的是包前缀（`startsWith`），否则是精确类名（`equals`）——
   精确类名用 `startsWith` 会把 `XModuleResourcesFoo` 也算进来。
   **只放行到具体类，不要放行整个 `android.content.res.`**：那个包里全是真正的
   framework 类，必须由 BootClassLoader 提供。
2. **插件里实现这几个类**（`box-plugins/plugin-xposed/src/main/java/android/...`）。
   包名必须是 `android.content.res` / `android.app` —— 不是能选的，模块按全限定名
   引用。同包还有个实际好处：`AssetManager` 的构造器是包级私有（`@hide`），
   只有同包才能 `new AssetManager()`。

**实现到什么程度（诚实说明）**：

| 类 | 状态 |
|---|---|
| `XResForwarder` | 完整（两个 final 字段 + 两个 getter，与官方逐字段一致） |
| `XModuleResources` | 完整：`createInstance(path, origRes)` + `fwd(id)`。`addAssetPath` 是 `@hide`，走反射；失败只打日志并返回空资源视图，**不抛异常**（抛了会打断整个 `handleLoadPackage`） |
| `XResources` | **部分**：替换表 + 12 个取资源方法的重写（`getString`/`getText`/`getBoolean`/`getInteger`/`getColor`/`getColorStateList`/`getDimension*`/`getDrawable`/`getTextArray`/`getStringArray`/`getIntArray`）+ `getFakeResId`/`addResource`/`DrawableLoader`/`DimensionReplacement`。**`setSystemWideReplacement` 是空实现**（需要 zygote 换系统 Resources）；`hookLayout` 未实现 |
| `AndroidAppHelper` | 只实现 `addActiveResource`/`getActiveResource`/`currentApplication`。官方的 `currentActivityThread`/`currentPackageName` 等**故意不实现** —— 虚拟化环境里 `ActivityThread` 看到的是宿主信息，照抄会给出**错的答案** |

**`XModuleResources` 继承 `XResources` 而不是 `Resources`**：对模块兼容（`XResources`
也是 `Resources`），额外多给 `setReplacement` 能力（模块对自己的资源做替换时能用）。
官方继承的是构建时生成的 `XResourcesSuperClass` dummy 类，目的是替换系统
`Resources`；本框架没有 zygote 注入点，做不到，也就不需要那个 dummy。

**资源 hook 入口的语义**：`handleInitPackageResources` **会被调用**，但
`resparam.res` 恒为 `null`（换不掉访客的 `Resources`）。模块写
`resparam.res.setReplacement(...)` 会 NPE —— 加载时 `XposedModuleLoader` 会打一条
警告说明，这是已知限制而非 bug。

**`currentApplication()` 的来源**：`ClientEntry` 在
`PluginEvent.AFTER_APPLICATION_CREATE` 里调 `AndroidAppHelper.setCurrentApplication(...)`
注入。官方是从 `ActivityThread.mInitialApplication` 反射取的，本框架那个字段指向宿主。

### 它曾经是核心模块

老版本是 `Bcore/box-xposed/`（`namespace xin.micro.blackbox.xposed`），被 `box-client`
以 `implementation` 依赖，唯一调用点是 `BClient.handleBindApplication` 里硬编码的
`XposedSupport.install(...)`。改成插件后：

| 老 | 新 |
|---|---|
| `box-client` 依赖 `box-xposed` | 宿主**完全不知道** Xposed 存在 |
| `BClient` 硬编码调 `XposedSupport.install(...)` | `BClient` 只派发 `PluginEvent.BEFORE_APPLICATION_CREATE`，插件自己接 |
| `app` 依赖 `box-xposed` 直接用 `XposedModuleManager` | 插件 `MainEntry` 用 `PluginApi.registerUi(...)` 注册 `XposedUiPage` |
| `XposedPaths.root()` = `<virtual>/cache/xposed/` | `XposedPaths.root()` = `<virtual>/cache/plugin-data/xposed/`（`PluginApi.getPluginDataDir()`）|
| `app/.../view/xposed/XposedManagerActivity` | `box-plugins/plugin-xposed/.../XposedUiPage`（纯代码 View） |

代价（已知且可接受）：**插件没启用 / 没安装 = Xposed 完全没有**。这是插件化的本意。

---

## 源码结构

全部在 `box-plugins/plugin-xposed/src/main/java/` 下，包名 `com.blackbox.plugin.xposed`
（模块侧 ABI 除外，见最后一行）：

| 路径 | 职责 |
|---|---|
| `com/blackbox/plugin/xposed/ClientEntry.java` | 虚拟应用进程入口：`onLoad` 注入 `XposedPaths`，`onEvent` 只处理 `BEFORE_APPLICATION_CREATE` → `XposedSupport.install(...)` |
| `com/blackbox/plugin/xposed/MainEntry.java` | 宿主主进程入口：`onLoad` 注入 `XposedPaths` + `api.registerUi(new XposedUiPage(api.getHostContext()))` |
| `com/blackbox/plugin/xposed/XposedSupport.java` | 模块装载门面：`loadConfig()` / `invalidateConfig()` / `install(pkg, proc, guestClassLoader, appInfo)` → `List<String>` / `getInstalledModuleIds()`。**任何异常都不外抛** |
| `com/blackbox/plugin/xposed/XposedPaths.java` | 全部路径；`init(File pluginData, File virtual)` 由入口注入（**不 import 任何宿主内部类**），首次注入时把老目录 `cache/xposed/` 的 `config.json` 与 `*.apk` 迁过来 |
| `com/blackbox/plugin/xposed/XposedLog.java` | tag `BlackBoxXposed`，阶段前缀 `[config]` / `[scope]` / `[inspect]` / `[loader]` / `[hook]` / `[call]`，`describe(Throwable)` |
| `com/blackbox/plugin/xposed/XposedUiPage.java` | 管理界面（`implements PluginUiPage`，纯代码 View）：安装 APK / 启停 / 删除 / 详情 / 作用域勾选 |
| `config/` | `XposedConfig`（内存模型）、`XposedConfigJson`（原样读写，**管理界面用它做读-改-写**）、`XposedConfigParser`（运行期解析，单条容错）、`XposedModuleConfig`、`XposedScope` |
| `loader/` | `XposedModuleLoader`（读 `assets/xposed_init`、解 so、chmod、建 ClassLoader）、`XposedFrameworkParentLoader`（标准 `DexClassLoader` 的父加载器：只放行框架前缀，其余交给 BootClassLoader）、`XposedModuleRegistry`（只增不减）、`LoadedXposedModule` |
| `hook/XposedHookEngine.java` | **唯一** import `xin.micro.blackbox.lsplant.*` 的插件类：`Member → 回调链`，`hookedMethodCount()` |
| `manage/` | `XposedModuleManager`（导入 / 启停 / 删除 / 作用域，宿主 UI 不碰文件与 JSON）、`XposedModuleEntry`、`XposedModuleInspector`、`XposedApkMetadata`、`VirtualAppScanner`（扫虚拟树枚举 BlackBox 内已装应用）、`ScopeAdvisor`（读 `assets/xposed_scope` + 扫 `classes.dex` 推推荐作用域）、`ScopePickerDialog`（作用域勾选界面） |
| `de/robv/android/xposed/**` | **模块侧 ABI**，包名故意保留原样：`XposedBridge` / `XposedHelpers` / `XSharedPreferences` / `XC_MethodHook` / `XC_MethodReplacement` / `XCallback` / `IXUnhook` / `XC_LoadPackage` / `XC_InitPackageResources` / `IXposedHookLoadPackage` / `IXposedHookZygoteInit` / `IXposedHookInitPackageResources` |

> `de.robv.android.xposed.*` 的包名**不能改**：几乎每个现成 Xposed 模块都是
> `import de.robv.android.xposed.XposedHelpers;` 编译出来的，改名等于所有模块失效。

---

## 两个入口各做什么

### `ClientEntry` —— 装模块（虚拟应用进程）

```java
onLoad(PluginApi api)
   ├─ api.getProcessType() != ProcessType.BAppClient → return false
   └─ XposedPaths.init(api.getPluginDataDir(), api.getVirtualRoot())

onEvent(PluginEvent event, Object... args)
   └─ event != BEFORE_APPLICATION_CREATE → return
         packageName        = args[0] (String)
         processName        = args[1] (String)
         guestClassLoader   = args[2] (ClassLoader)
         appInfo            = args[3] (ApplicationInfo)
         XposedSupport.install(packageName, processName, guestClassLoader, appInfo)
            包在 try/catch(Throwable) —— Xposed 失败不能让访客启动失败
```

**时机要求**：`BEFORE_APPLICATION_CREATE` 在 `LoadedApk.makeApplication` **之前**、
`VMCore.load()` 之后。晚于 `makeApplication` 就会错过访客 `Application` 的
`attachBaseContext`，典型表现是「模块日志有、hook 不生效」。这也是为什么宿主专门加了这个
事件，而不是复用 `AFTER_APPLICATION_CREATE`。

### `MainEntry` —— 注册界面（宿主主进程）

```java
onLoad(PluginApi api)
   ├─ api.getProcessType() != ProcessType.Main → return false
   ├─ XposedPaths.init(api.getPluginDataDir(), api.getVirtualRoot())
   └─ api.registerUi(new XposedUiPage(api.getHostContext()))
```

界面与运行期共用同一套 `config/` + `manage/` 代码：**装得进就一定加载得起来**，
不存在「UI 认为合法、loader 认为非法」的两套规则。

### `XposedUiPage` —— 管理界面

`implements PluginUiPage`，纯代码 View（`ScrollView` + `LinearLayout` + `Button` +
`CheckBox` + `AlertDialog`），只用 framework 控件 —— 插件 dex 里没有 appcompat 的
`RecyclerView` / `SwitchCompat` 运行期保证，能不用就不用。

功能与老的 `XposedManagerActivity` 一致：

| 交互 | 行为 |
|---|---|
| 顶部「安装模块 APK」 | `host.pickFile("*/*", callback)` → 弹框确认模块 ID（默认取文件名，`XposedModuleManager.deriveId`）→ `importModule(id, input)` |
| 顶部「刷新」 | 重读 `config.json` 并重建列表 |
| 点击某行 | 详情弹框：ID / 模块 API / 框架 API / 状态 / 作用域 / 推荐应用的包名 / APK 大小；按钮「作用域」「复制」 |
| 长按某行 | 删除确认（同时删 APK 与解压产物） |
| 右侧开关 | `XposedModuleManager.setModuleEnabled(...)`；坏条目（APK 缺失 / 无效）不给切换 |
| 详情里「作用域」 | 打开 `ScopePickerDialog`：BlackBox 内应用列表（勾选）+ 手动输入框，带「推荐」「无副本」标签 |
| 安装时的模块 ID | `AlertDialog` 里 `EditText` 套一层带左右 padding 的 `FrameLayout`。**不要给 `EditText` 本身加水平 padding**：下划线按控件自身边界绘制，加 padding 只会把文字推离下划线 |

列表行只显示名称 / `APK 文件名 + 作用域` / `API x · 启用状态` 三段 —— **不再显示 native .so
清单与 classes.dex 状态**（那些是导入期的检查项，不是用户需要看的信息；排查靠 logcat）。

作用域界面的推荐标签**只是提示，绝不自动勾选**：`ScopeAdvisor` 的两个信号都不够可靠 ——
`assets/xposed_scope` 是少数模块才有的非标准文件，扫 `classes.dex` 找 `L…;` 类描述符只能证明
「模块引用了某个包」，模块完全可以 hook 一个自己并不作为作用域声明的包。让用户自己确认。
详情里则会把这些推荐包名原样列出来，因为详情是排查「为什么没生效」时最先打开的地方。

**作用域列表的来源是虚拟树，不是设备安装列表**：作用域决定模块要不要进某个访客进程，
访客只能是 BlackBox 里装过的应用。设备装了但没导入 BlackBox 的包永远不会出现在访客进程里，
列出来只会让用户选到永远不生效的条目。`VirtualAppScanner` 因此直接扫
`<virtual>/data/app/<pkg>/`，并要求 `package.conf` 存在 —— 这与宿主
`Settings.scanPackage()` 的判据一致（缺 `package.conf` 的目录会被当坏包删掉），
所以列表与宿主「应用」页看到的完全相同。不走 `BPackageManager` 的原因有两个：它在
`box-client` 里、运行期依赖服务进程，界面一旦在服务没起来时打开就会抛；而作用域只有
「包名」一个维度，不需要按 userId 分组。显示名优先从虚拟树里的 `base.apk` 用
`getPackageArchiveInfo` 读（必须把 `sourceDir`/`publicSourceDir` 指向副本，否则资源解析
失败退回包名），读不到再退回宿主同名包。系统应用是**引用安装**，没有 `base.apk` 副本，
行上标「无副本」。

**`config.json` 损坏时弹框而不是显示空列表**：空列表会诱导用户重新导入、把原配置覆盖掉。

---

## hook 链与回调语义

`hook/XposedHookEngine.java` 把「一个目标 `Member`」和「N 个模块回调」解耦：LSPlant 对同一个
`Member` 只能 hook 一次，所以第一次 `hookMethod` 装 LSPlant，之后只往链上加 `HookRecord`，
链空了才 unhook。回调存进 `Member → HookedMethod.records`，每次变更重排成**不可变快照**
（调用期间不持锁，否则回调里再 hook 会死锁）。

| 阶段 | 顺序 | 说明 |
|---|---|---|
| before | priority **降序**（`PRIORITY_HIGHEST=10000` 最先），同 priority 按注册顺序 | 任一回调 `setResult` / `setThrowable` 后，**剩余 before 不再执行** |
| 原方法 | — | 只要没有回调主动短路就照常执行 |
| after | 与 before **逆序**（后进先出） | 只对「已执行过 before」的回调执行；高优先级的 after 最后收尾，能看到低优先级的改动 |

**异常策略（与 rovo89 的 `handleHookedMethod` 对齐）**：

- before 回调抛异常 → `XposedLog.e` 记日志，`param.clearResult()` 复位，**继续往下走、原方法照常执行**。
  **绝不能**改成 `setResult(默认值)` 短路。
- after 回调抛异常 → 记日志，并把 `result` / `throwable` 回滚到该回调执行前的值。
- **真机踩过**：QAuxiliary 的 xp51 兼容层在 before 里调 `getObjectExtra`/`setObjectExtra`，
  `XCallback.Param` 缺这两个方法就 `NoSuchMethodError`。旧策略把这次「无害异常」当成短路，
  `QFixApplication.attachBaseContext` 被整段跳过 → `Application` 没有 base context →
  `QFixApplication.onCreate` 里 `getPackageManager()` / `onCreate()` NPE →
  `RuntimeException: Unable to makeApplication` 直接崩访客。**一个模块的 API 缺失不该升级成访客崩溃。**

---

## 配置与路径

`XposedPaths.root()` = 插件私有数据目录 `<virtual>/cache/plugin-data/xposed/`，
**整个宿主共享一份**（所有进程读同一个 `config.json`，模块归档也只有一份）：

```
<virtual>/cache/plugin-data/xposed/
├── config.json          启动时读取的配置
├── <id>.apk             模块归档（Xposed 模块就是普通 APK）
├── lib/<id>/            从模块 APK 解出来的 lib/arm64-v8a/*.so
├── odex/<id>/           DexClassLoader 的优化目录
├── dex/<id>/            仅在 APK chmod 只读失败时才用的副本目录
└── prefs/               XSharedPreferences 读取的 XML 目录
```

`config.json` schema（`config.example.json` 是同名示例）：
`{apiVersion:1, enabled:bool, modules:[{id, apk, enabled, scope}]}`。
`id` 正则 `[A-Za-z][A-Za-z0-9_.-]*`、`apk` 必须匹配 `[A-Za-z0-9][A-Za-z0-9_.-]*\.apk`（防路径穿越），
`apk` 缺省 = `<id>.apk`。**解析单条容错**：坏条目跳过并打日志，只有 JSON 语法错或
`apiVersion != 1` 才整体停用；文件不存在 = `XposedConfig.empty()`，**永不抛异常**。

**迁移**：`XposedPaths.init` 第一次被调用时，如果老目录 `<virtual>/cache/xposed/` 存在、
新目录还没有 `config.json`，就把里面的 `config.json` 与 `*.apk` 拷过来（失败静默）。
老用户升级后模块不会「全没了」。

---

## 陷阱

- **`de.robv.android.xposed` 包名不能改**：那是所有现成模块的编译期 ABI。
- **模块的加载器必须是标准 `dalvik.system.DexClassLoader`**，父加载器用
  `XposedFrameworkParentLoader`，**不能**再写 `XposedModuleClassLoader` 这样的子类。
  带 native 的模块（典型是反作弊 / 加固类）会读
  `getClass().getClassLoader().getClass().getName()` 判断自己是否被私有加载器接管，
  认不出来就拒绝注册 native，日志里是
  `Unsupported class loader: java.lang.Class<com.blackbox.plugin.xposed.loader.XposedModuleClassLoader>`，
  表现为「模块加载完成、hook 数为 0」（`vhax_1.0.220` 就是这样）。
- **`XposedFrameworkParentLoader` 的框架前缀表必须包含 `com.blackbox.plugin.xposed.`**：
  插件自己的框架类也必须由宿主提供，否则模块拿到的 `XposedBridge` 可能是另一份，类型不匹配。
- **模块 APK 必须先去掉写位才能喂给 `DexClassLoader`**（ART 拒绝加载可写 dex）。
  `importModule` 时 chmod 0444，运行期 `XposedModuleLoader.ensureReadableDex` 再兜一次。
- **`dex/<id>/` 不能并到 `odex/<id>/`**：后者是 `DexClassLoader` 的 dex 输出目录，
  塞 `.apk` 会被 ART 当待优化产物扫到。
- **管理界面的编辑必须走 `XposedConfigJson`**（JSONObject 原地改 + 固定键序 + 原子替换），
  **不能走 `XposedConfigParser`**：解析器会丢坏条目、也丢未知字段，用它做「读-改-写」等于
  点一次开关就把用户手写的配置抹掉。
- **先落 APK 再写 config**（反了会留下「配置有、文件无」的条目，每次启动打 `apk missing`）。
- **启停只改 `modules[].enabled`，不改 APK 文件名** —— 与插件系统自己的
  `<id>.zip ↔ <id>.zip.disable` **相反**，照抄插件实现会写出运行期不认的孤儿文件。
- **lsplant 规则**：`hook/XposedHookEngine.java` 是唯一 import lsplant 的插件类，
  以后换 hook 后端只改这一个文件。
- **`XCallback.Param` 必须是 api82 的完整签名**：`getExtra()Landroid/os/Bundle;`、
  `getObjectExtra(Ljava/lang/String;)Ljava/lang/Object;`、
  `setObjectExtra(Ljava/lang/String;Ljava/lang/Object;)V`。少一个就是模块 `NoSuchMethodError`。
  `Param` 在 api82 里**不是泛型**，`MethodHookParam extends XCallback.Param` 也不带类型实参 ——
  泛型化会让 `getExtra()` 的擦除签名变成 `()Ljava/lang/Object;`，链接期照样炸。
- **before 回调抛异常 ≠ 短路**：见上文「hook 链与回调语义」。把模块异常翻译成
  「原方法不执行」会把 `attachBaseContext` 这类生命期方法整段跳过，代价是访客直接崩溃。

---

## 延伸阅读

- 插件体系总览：[README.md](./README.md)
- Java ABI 与三进程加载：[20-java/06-plugin-system.md](../20-java/06-plugin-system.md)
- Gradle 层：[10-modules/plugins.md](../10-modules/plugins.md)
- 模块依赖与「Xposed 去哪了」：[Bcore/module.md](../../../Bcore/module.md)
- 知识库：`AGENTS_MEMORY.md` §3.7「Xposed 插件」
