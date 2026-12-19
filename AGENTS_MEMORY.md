# BlackBox 项目记忆（给 AI / 新会话）

> **先读本文件**，不要重新满仓库 grep 探索。这里只放「读代码看不出来、或要花很久才能挖到」的东西：
> 架构、硬规则、踩过的坑、根因、环境事实。
>
> **维护约定**
> - 每个事实只在一处写全，别处用 `§x` 引用，不复述；**加内容前先想能不能改旧行**。
> - 本文件是知识库不是工作日志：已解决的问题压成规则或一句结论，§8 只留「改了什么 / 为什么」一行。
> - 行号以工作区 **HEAD `4a759b6`（0.9.5-W）** 为准；改代码后行号会漂，**符号名才是真锚点**，
>   行号只是省一次搜索的提示，定位不到就按符号名 grep。
> - 新增/修改系统级问题时同步 §5 与 §8。

---

## 1. 项目是什么

Android **应用虚拟化 / 多开框架**（VirtualApp 风格，自研）。宿主包名 `xin.micro.blackboxa64`，
在宿主进程里 hook 系统服务 + 替换 `Instrumentation` / `ClassLoader` / `IBinder`，让访客 APK
（`cn.kuwo.player`、Termux、游戏等）以「免安装」方式跑在宿主进程 / 子进程里。

- **纯 Java**（`0.8.16` 起宿主已无 kotlin-stdlib）+ native **C11**（Dobby inline / ByteHook PLT / ShadowHook / LSPlt PLT /
  LSPlant / syscall 观察点）。**native 层已全面 C 化**：只剩 4 个 C++ 桥接 TU（见 §4.7a），其余 `.c` 一律
  `-std=gnu11` + `_GNU_SOURCE`，禁止 C++ 语法。规范见 `Bcore/box-native/src/main/jni/C_STYLE.md`。
- **只支持 arm64-v8a**，无 32 位。**代码库已深度定制，不要照搬 VirtualApp 原版结构。**

| 路径 | 内容 |
|---|---|
| `app/` | 宿主 App（UI、应用列表、设置、插件管理 + 通用插件界面容器 `PluginUiActivity`），namespace `xin.micro.blackboxa` |
| `Bcore/src/` | `BlackBoxCore` 入口 + `server/`（进程/包/Activity/广播/Job/账户/定位/link 服务端）+ `main/jni/`（宿主 `libbmlink.so`：`bmlink.c` + **service 专属**的 `link/link_service.*`、`link/link_ancestry.*`，见 §4.7） |
| `Bcore/box-client/` | 客户端 hook 主体：`hook/`（框架 + `proxies/` 50 个目录 + `delegate/` + `fixer/`）、`provider/`、`env/`、`managers/`、`stub/`。**插件 ABI 已不在这里**（搬到 `box-share/plugins/`），只保留事件派发 |
| `Bcore/box-share/.../share/plugins/` | **插件 ABI**（七类）：`BlackBoxPlugin` / `PluginApi` / `PluginDescriptor` / `PluginEvent` / `PluginManager` / `PluginUiPage` / `PluginHost`；加载点在 `ProcessCore.init()`，见 §3.6 |
| `Bcore/box-share/` | `BEnvironmentX`、`PathRedirect`、实体类、`server/` 共享接口（26 个 `.aidl`）、`utils`（`ProcessCore`、`BuildCompat`…）、**`plugins/` 插件 ABI**（见上） |
| `Bcore/box-native/` | native：`src/main/jni/{config,hook,common,io,exec,hide,syscall,crc,link,lsplant}/` + 根目录 `preload.{c,h}` / `vmcore.c` / `vm_vpid.h` / `prefix.h` / `prefix_vmcore.h` / `log.h`。**每个子目录只有一个 `<模块>.h`**（`config/config.h`、`hook/hook.h`+`hook/backends.h`、`common/util.h`+`common/syscall_util.h`+`common/containers.h`、`io/io.h`、`exec/exec.h`、`hide/hide.h`、`syscall/syscall.h`、`crc/crc.h`、`link/link.h`、`lsplant/lsplant-bridge.h`+`lsplant/lsplant-helper.h`+`lsplant/lsplant-unhook-guard.h`）。`jni/link/` 只放访客侧 + 两端共用（`link.h` + `link_client/link_hidden/link_registry/link_socket/link_shm.c`），**service 侧不在这里** |
| `Bcore/android-mirror/` | `android.*` 隐藏 API 的反射镜像（`mirror.xxx` + `RefClass`/`RefMethod`/`Singleton`） |
| `Bcore/lib-lsplant/` | LSPlant 依赖封装（**仅供插件使用**） |
| `plugins/` | **全部插件源码**：`plugin-kirito`（QQ 检测修补，含 native）、`plugin-boxdebug`（调试浮窗，**Java space + Native space 双模式，自带 native（Dobby）**，包名 `com.boxdebug` 保持不动）、`plugin-example`（模板，三入口全声明 + 最小 native + 示例界面）、`plugin-xposed`（Xposed 支持，**原 `Bcore/box-xposed` 模块**，见 §3.7）、`plugin-cfxf`（超凡先锋碰撞体读取 + 悬浮窗，**纯自读内存、无 hook**，见 §5.14） |
| `gradle/` | `consumer-rules.pro`（唯一 R8 规则）+ `package-plugin.gradle` + `plugin-common.gradle`（插件公共构建脚本） |
| `docs/doc/` | 8 篇早期设计文档：`Hooks_About.md`、`Hooks_AboutBinder.md`、`proxyX-readme.md`、`plugin_ai.md`、`Server_manager-readme.md`、`AboutLaunchApk{,2}.md`、`README_UESLESS.md` |
| `docs/` | `link.md`（native link 全量文档）、`new-struct.md`、`struct/`（44 篇架构文档，入口 `docs/struct/README.md`，见 §7） |
| `logs/`、`.tmp/` | 开发者日志（gitignored）、临时查资料目录（见 §7） |

模块依赖（以 `build.gradle` 实际声明为准，`Bcore/module.md` 是理想分层方向）：

```
app → Bcore, box-share, box-client
Bcore → android-mirror, box-share, box-client, box-native
box-client → android-mirror, box-share, box-native
box-share → android-mirror
plugin-* → box-share, box-client, box-native（全部 compileOnly）
```

**插件模块的 Gradle 路径是平铺的**：源码在 `plugins/plugin-xxx/`，但 `settings.gradle` 用
`project(':plugin-xxx').projectDir = new File(settingsDir, 'plugins/plugin-xxx')` 重定向，
命令行永远是 `./gradlew :plugin-kirito:packagePlugin`，**不要**写 `:plugins:plugin-kirito`。
新增插件必须在 `settings.gradle` 里同时补 `include` 与 `projectDir` 两行（只写 `include` 会报
`project directory does not exist`）。

---

## 2. 构建 / 协作约束

- **AGENTS.md 硬约束：只交付代码，不编译、不运行、不跑测试。** 验证 = 静态检查
  （括号/引用/签名/编码/符号是否存在于 `libc.map.txt`）。日志由开发者手动编译运行后发回。
- 根 `build.gradle`：AGP `9.2.1`、`compileSdk 37`、`targetSdk 34`、`minSdk 23`、
  `buildToolsVersion 37.0.0`、`options.release = 21`（Java 21）、NDK `28.2.13676358`、CMake `3.22.1`。
- `versionName/versionCode` 在根 `ext` 里，实际发布版本号写在 commit message（当前 `0.9.6-W`）。
- **Java 命名规范（0.9.6-W 起强制）**：①字段/局部变量/参数一律小驼峰，**没有 `m`/`s` 匈牙利前缀**；
  ②标识符里的连续大写缩写折叠成小驼峰（`getVPid`→`getVpid`、`userID`→`userId`、`setVPID`→`setVpid`、
  `isMIUI`→`isMiui`、`is360UI`→`is360Ui`），但 `V` 视为独立单词保持大写，`getVPackageName` /
  `getVProcessName` 不动；③`native` 声明的 Java 方法统一 `native_` 前缀，重命名时**必须同时改
  C++ 的 `Java_*` 导出符号**（方法名里的 `_` 在符号里编码为 `_1`，全仓无 `RegisterNatives`）；
  ④值类大写下划线常量、AIDL 生成的 `I*` 接口与 `proxyIInterface`/`putIBinder`、
  外部 API（`getJSONObject`/`randomUUID`/`serialVersionUID`）**一律不改**；
  ⑤**`Bcore/android-mirror` 的 `m*` 字段名绝对不能改**（`RefClass`/`RefObject` 按字段名反射真机成员），
  业务侧对真机字段的 dot 访问（`mirror.android.wifi.WifiInfo.mBSSID`、`record.mTarget`）同样保留。
- `minSdk 23` 且**全项目未开 core library desugaring** → **不能用 `java.util.function.*`、
  Stream、`List.of` 等**；需要函数式参数时在类内自定义 `interface`。
- 根目录 `binst.sh`（构建并安装宿主 APK）是开发者本地脚本，默认不要动；插件侧每个插件一份
  `plugins/plugin-<id>-build-push.sh`（`packagePlugin` + `adb push <id>.zip /sdcard`），同样不动。
- `DEVELOPER.md` 三条硬约束：**① `PathRedirect.java` 是 `io/redirect.c` 的 Java 实现，逻辑改动
  必须两边同步；② lsplant 只给插件用，主项目内禁止（此前 `box-xposed` 是唯一例外，现在它也已经是
  插件 `plugins/plugin-xposed`，**规则再无例外**，见 §3.7）；
  ③ native 覆盖原生 ELF 直接执行，有些进程里没有 Java 空间。** 另有总则：时刻清理淘汰代码，
  不向后兼容。

### 2.1 插件的构建约定（`gradle/plugin-common.gradle`）

插件 `build.gradle` 只有三行有效内容，其余由公共脚本提供：

```groovy
plugins { id 'com.android.application' }
ext.pluginId = 'kirito'                       // 决定 zip 名，也决定 applicationId
android { namespace = 'com.kirito.plugin' }
apply from: rootProject.file('gradle/plugin-common.gradle')
```

- 公共脚本按 `project.file('src/main/cpp/CMakeLists.txt').isFile()` 自动判断有无 native：
  没有就跳过 `externalNativeBuild`、abiFilters 与 Dobby 开关，`includeNativeLibraries=false`
  只打 `classes.dex` + `boxplugin.json`；`plugin-boxdebug` 现在是**有** native 的（`libboxdebug.so`，
  内部 `add_subdirectory` 编一份 Dobby）。
- 产物是 **zip 不是 APK**：`./gradlew :plugin-kirito:packagePlugin` →
  `plugins/plugin-kirito/build/outputs/plugin/kirito.zip`（`boxplugin.json` + `classes.dex` + `lib/arm64-v8a/*.so`）。
- 三条不能破的约定：
  1. 依赖只能用 `compileOnly` 引 `:Bcore:box-share` / `:Bcore:box-client` / `:Bcore:box-native`。
     用 `implementation` 会把 `BlackBoxPlugin` 接口再打一份进插件 dex，宿主 `instanceof` 直接失败。
  2. **不能开混淆**（公共脚本已把 debug/release 的 `minifyEnabled` 都钉死 false）：宿主按
     `boxplugin.json` 的 `clientEntryClass` / `mainEntryClass` / `serviceEntryClass` 字符串反射加载。
  3. **`boxplugin.json` 的 `id` 必须等于 zip 文件名**（§3.6）。
- 改包名要同步四处：`namespace` / java 包目录 / `boxplugin.json` 的三个 `*EntryClass` /
  JNI 符号 `Java_<pkg>_<Class>_<method>`。
- **`apiVersion` 必须是 2**（`PluginManager.API_VERSION = 2`）。api2 = 三进程入口 + `PluginApi`
  + 界面注册；api1 的 `mainClass` / `onLoad(File)` 已删，老插件必须重新打包。
- Kotlin：三个插件当前**全是纯 Java**，公共脚本也不加 `kotlin-stdlib`。但 AGP 9 的
  `android.builtInKotlin` 默认开启，往 `src/main/{java,kotlin}` 放 `.kt` 会直接编。
  ⚠️ **宿主从 `0.8.16`（`8af4cf0`）起已移除所有 `kotlin-stdlib` 依赖**（`ext.kotlinVersion = '2.2.10'`
  与四个模块的 `implementation ...kotlin-stdlib` 一并删除），所以插件**不能**假设运行期有 stdlib：
  真要写 `.kt` 就自己 `implementation` 一份，否则 `NoClassDefFoundError: kotlin/jvm/internal/Intrinsics`。
- 插件自己的 native 库想用 Dobby：CMake 里
  `get_filename_component(DOBBY_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../../Bcore/box-native/Dobby-latest" ABSOLUTE)`
  —— 从 `plugins/plugin-x/src/main/cpp` 上溯 **4 级**才是仓库根。

### 2.2 构建性能（`0.8.13`/`5bc17dc` 做的优化，别再改回去）

基线 `build/reports/profile/profile-2026-11-06-21-30-28.html`（`:app:assembleDebug`，总 2m23s）：

| 瓶颈 | 基线 | 处理 |
|---|---|---|
| `buildCMakeDebug[arm64-v8a]` | 44.7s | 加 PCH |
| `DexingWithClasspathTransform`（box-client `classes.jar`） | 27.4s | **动不了**（见下） |
| 库模块 javac 串行 | 8.2+11.7+5.9+4.0s | `org.gradle.parallel=true` 后重叠 |
| Configure Projects | 9.99s | 配置缓存 |

已落地的开关（`gradle.properties` 有逐条注释，这里只记「为什么」）：

- `-Xmx3072m -XX:MaxMetaspaceSize=768m`：10 个模块 + AGP 9 + D8 常驻，2g 时 dexing 反复 Full GC。
  **这台机器只有 4 核 10G 且 swap 常年满（§7），堆再往上加会开始换页。**
- `org.gradle.parallel=true`（各模块只靠 `project()` 依赖，安全）、`org.gradle.caching=true`、
  `org.gradle.configuration-cache=true` + `.problems=warn`（故意留 warn：AGP 万一配置期不兼容，
  降级为「本次不复用」而不让构建失败）。
- **`org.gradle.configureondemand` 已删除**：与配置缓存不兼容且切碎 task graph。不要加回来。
- `gradle/package-plugin.gradle` 的 `doLast` 不再访问 `project.*`（执行期引用 `Project` 是配置缓存违规）。
  但 **`dependsOn` 里的 `tasks.named('assembleRelease')` 必须留在 `tasks.register` 的配置闭包里**：
  本脚本在项目 evaluate 期 apply，那时 AGP 还没建该任务，提前求值会 `Task ... not found`。
- 仓库声明收敛到 `settings.gradle` 的 `dependencyResolutionManagement`（`PREFER_SETTINGS`，6 个仓库）；
  `buildscript{}` 的仓库**不能**搬（它解析构建脚本自身 classpath）。
- 关掉的 buildFeatures（都静态确认过无消费者）：`app`/`Bcore` 的 `buildConfig`、`Bcore`/`box-client` 的 `aidl`。
  **`viewBinding = true` 必须留着**，且 `dataBindingGenBaseClassesDebug` 不是 databinding
  （`DataBindingGenBaseClassesTask` 带 `enableViewBinding`，即使没有 `<layout>` 也消不掉）。

#### native PCH（`box-native/.../jni/prefix.h` / `prefix_vmcore.h`）

59 个 TU 的时间几乎全花在反复解析 libc/NDK/STL 头（`map_hider.c` 这种几百行文件单次 8~9s）。

```cmake
target_precompile_headers(vmpreload PRIVATE .../prefix.h)
target_precompile_headers(vmcore    PRIVATE .../prefix_vmcore.h)
target_compile_definitions(vmpreload PRIVATE _GNU_SOURCE)
target_compile_definitions(vmcore    PRIVATE _GNU_SOURCE)
```

三个**看起来能删、删了就静默失效**的点：

1. **`_GNU_SOURCE` 必须写在 `target_compile_definitions`**：15 个 TU 自己在首行 `#define _GNU_SOURCE`
   （带 `#ifndef` 守卫）。命令行没有时，这些 TU 在自己 define 之后进入 GNU 模式，与 PCH 记录的宏
   状态不符 → **clang 静默丢弃 PCH**，编译照常成功、只是完全没加速。
2. **PCH 里不要放项目自己的头**（`log.h`、`io_state.h`）：一改就 PCH 失效 = 整模块全量重编。
3. **Dobby 子目录不要加 PCH**：vendored、`-std=c++11`，与 `-std=c++20 -fexceptions -frtti` 不兼容，
   且 111 个 TU 大多是 arch 分支空文件。

#### 明确「动不了」的事（别再花时间试）

- **27.4s 的 `DexingWithClasspathTransform`**：`minSdk 23 < 24` 时 `needsClasspath()` 为真，
  box-client 的 `classes.jar` 必须走 classpath desugaring。只有把 `minSdk` 提到 24 才能省
  （产品决定，未做）。`android.enableApiModelingAndGlobalSynthetics=false` 也不行，会把必需的也打掉。
- **`generateDebugGlobalSynthetics`（8.7s）**：`isGlobalSyntheticsEnabled()` 在
  `debuggable && javaLevel >= 14`（本项目 Java 21）时已为 true。
- **`android.enableNativeCompilerSettingsCache` 是死开关**：AGP 9.2.1 里没有代码读它。
- **`.cxx` 目录会因 CMake `arguments` 变化而换 hash 目录**（`.cxx/Debug/` 下已积累 4 个，136MB）。
  改 `box-native/build.gradle` 的 `arguments` = 全新目录 + native 全量重编。

---

## 3. Java 侧

### 3.1 进程模型与初始化

- 进程：宿主主进程 + `宿主包名:p0`、`:p1`…（`ProcessType.BAppClient`，访客运行处）+ `:black`（服务端）。
- `ProcessCore.getInstance().isVirtualProcess()` 判是否访客进程；`getHostPackageName()` 取宿主包名。
- **进程身份只有四个值**（`ProcessRecord` / `ClientConfig`）：`vpid`（虚拟进程号）、`parentVpid`（父进程的
  vpid，虚拟应用主进程为 `-1`）、`vuid`（`userId * 100000 + 访客 appId`）、`userId`。**没有 `uid`**：
  虚拟进程真身就是以宿主 uid 运行的，要真实 uid 取 `Process.myUid()`、要宿主 appId 用
  `BUserHandle.getAppId(info.uid)` 现算。也没有 `baseVUid` 与 `ClientConfig.token`（都删了）。
- **vpid 分两个池**：虚拟应用主进程占 `0 .. StubManifest.FREE_COUNT-1` 的 stub 槽位（同时进
  `processMap`，可按 vuid+进程名查）；它 fork / exec 出来的子孙进程从 `StubManifest.CHILD_VPID_START`（100）
  起分配，**只进 `pidsSelfLocked`**（同名不进 `processMap`，否则会顶掉父记录），由
  `BProcessManager.createChildProcess(parentVpid, pid)` 登记、`onLinkClientGone(pid)` 回收 —— **后者只在进程
  真的没了时才回收**（连接断开 ≠ 进程退出，`exec` 会先关 socket 再换镜像，见 §5.7O）。
- 初始化顺序（`BlackBoxCore.java`，`doAttachBaseContext`:146 → `doCreate`:200 两段）：

  | 行 | 动作 |
  |---|---|
  | `:149` | `HiddenApiBypass.addHiddenApiExemptions("")` → **隐藏 API 反射基本可用** |
  | `:153-154` | `ProcessCore.init` / `getProcessType` |
  | `:156-159` | Main 分支：`initJarEnv`（插件同步/加载已在 `ProcessCore.init` 里做） |
  | `:175` | `DaemonService.start`，**对所有进程**（注释 :161-174：避开 Android 11+ Cached Apps Freezer 的 `Transaction failed because process frozen`，且必须早于 `HookManager.init`，否则虚拟 AMS 改写 `bindService` 导致保活失败） |
  | `:179` | 非 Server 进程走 `DaemonService.keepAlive` |
  | `:185` | Server（`:black`）走 `LinkEncapsulation.init()` |
  | `:193-194` | `BAppClient` 分支：`ClientMain.init()` + `HookManager.get().init()` |
  | `:200` `doCreate` | 三分支：虚拟进程 `ContentProviderDelegate.init`、主进程 `DaemonService.start`、非 Server `initService`；`:209` 再 `DaemonService.start` 一次 |

- `HookManager.init()`(:102) 自身也用 `isVirtualProcess()` 再包一层；`injectAll()` 定义 :310、
  由 `:295` 调用、`checkEnv`(:298) 只在 `isBadEnv()` 为真时补一次 `injectHook()`。
  对每个 `IInjectHook` **先 `injectHook()` 再按 `isBadEnv()` 打日志**：单条注入抛异常只被 catch
  记录，不中断整轮。
- 噪音：`VA-HookManager: checkEnv: XxxStub is bad env`（只有那 6 个非 binder 注入器还会打；
  binder 服务的 hook 现在按描述符登记，缺服务的表现是 `register()` 里 `Log.w` 后跳过）。
  `injectAll()` 的文案是 `injectAll: XxxStub is bad env`（`Log.e`），与 `checkEnv` 的
  `Log.d` 前缀不同，但都是「环境不佳仍注入」的正常路径。

### 3.2 Hook 框架（`box-client/.../hook/`）

| 类 | 作用 |
|---|---|
| `IInjectHook` | `injectHook()` + `default boolean isBadEnv() { return false; }`（只影响日志）。现在**只剩非 Binder 代理**的实现者：`HCallbackStub` / `AppInstrumentation` / `PermissionCacheCompat` / `LockSettingsStub` / `SystemUpdateStub` / `WifiScannerStub` |
| `HookManager` | `init()` 第一句 `NativeBinderInterceptors.install()`，随后只 `addInjector` 上面那 6 个；`injectAll()`、插件事件派发。**所有 Binder 服务 hook 已不走 `injectors`** |
| `BinderMethodHook` | **唯一 hook 基类**：`beforeHook(Object[] args)`；`returnsNullResult()` 区分「不拦」与「拦并返回 null」（void 方法的截断型 hook 必须覆写为 true，否则被当成不拦截而转发）；`isEnable()` 默认 `isVirtualProcess()`。**没有 afterHook** —— ask-real 用 `NativeCalls` 在 `beforeHook` 里拿真实结果再加工 |
| `AidlParcelCodec` | AIDL 参数/返回值的统一编解码（按方法**声明**类型 + 编码变体自协商）。支持 `AttributionSource`（走 `AttributionSourceState.CREATOR` + `AttributionSource(state)` 构造器，绕过 `enforceCallingUidAndPid`）与 `out`/`inout` 方向表（`NativeBinderRegistry.Interface` 第 4 个参数）；写 reply 的 Parcelable 一律带 `PARCELABLE_WRITE_RETURN_VALUE` |
| `NativeBinderRegistry` | 「描述符 → `Interface`」登记表（定长 128，读无锁）。`Interface(descriptor, interfaceClass, hooks[, outParams])`：注册期扫 `TRANSACTION_*` 建 `code→方法名`、按名字建 `name→Method`；`dispatch` 解码 → 跑 hook → 写 reply |
| `NativeBinderInterceptor` | native 回调的唯一 Java 入口：`onTransact(String descriptor, int code, Parcel data, Parcel reply, int argsOffset)`，签名被 native 的 methodID 缓存硬编码 |
| `binder/NativeBinderInterceptors` | **全部 62 个服务 `XxxStub.register()` 的接线处**（`install()` → `NativeBinderRegistry.install()` → 逐个 `register()`），外加 `IDeviceIdentifiersPolicyService` |
| `binder/NativeCalls` | **ask-real 唯一入口**：`call(service, method, args...)` / `callQuietly(...)` / `callOn(binder, ...)` / `interfaceOf(descriptor)` / `binderOf(service)`。内部用 `ServiceManager` + `$Stub.asInterface` 反射解析、缓存 proxy 与 `Method` |
| `delegate/` | `InstrumentationDelegate`、`AppInstrumentation`、`ContentProviderDelegate`、`ServiceConnectionStubX`、`ActivityLifecycleDelegate` |
| `fixer/` | `ContextFixer`（attribution source、包名、Base 重定向）、`ActivityFixer` |
| `proxies/` | 48 个目录，每个系统服务一个（`am`、`pm`、`context`、`app`、`telephony`…）。每个类都是 `public final class XxxStub { public static void register() }`，不再继承任何基类 |

> **已删除（整条 dynamic proxy 路线）**：`ClassInvocationStub`、`BinderInvocationStub`、`InvocationBridgeBinder`、`MethodHook`、`BinderProxy`、`hook/base/**`、`BinderInvocationStubX`（更早删除）、`proxies/libcore/OsStub`、`proxies/vm/WindowManagerStub`、`proxies/context/providers/VContentProvider`、`hook/delegate/ServiceConnectionDelegate`、mirror `IServiceConnectionBaklava`/`IServiceConnectionO`、`PluginEvent.ON_PREPARE_PROXY`。

**服务入口只有一个范式**（所有 `proxies/*`）：

```java
public final class XxxStub {
    private static final String DESCRIPTOR = "android.xxx.IXxx";
    private static final String SERVICE = "xxx";
    private XxxStub() {}
    public static void register() {
        Class<?> c = NativeCalls.interfaceOf(DESCRIPTOR);
        if (c == null) { Log.w(TAG, ...); return; }
        try { ... NativeBinderRegistry.register(new Interface(DESCRIPTOR, c, hooks[, outParams])) ... }
        catch (Throwable t) { Log.e(TAG, ...); }   // 注册期异常不能打断 HookManager.init()
    }
}
```

- 描述符 = AIDL 的 `interface` 全限定名，**必须逐字一致**；服务名 = `ServiceManager` 里的名字。
- 接口类一律 `NativeCalls.interfaceOf(DESCRIPTOR)`（`Class.forName` 解析 @hide 接口，**不需要为每个接口写 mirror**；访客进程已做 `HiddenApiBypass.addHiddenApiExemptions("")`）。
- 改了参数想生效 → 必须 `NativeCalls.call*` 自己再问一次真实服务（native 侧未认领时转发的是调用方原始 Parcel，改 `args` 不影响转发）。
- 带 `out`/`inout` 参数的少数方法（Wallpaper / Location.sendExtraCommand / WindowSession / IActivityManager.getMemoryInfo+getMyMemoryState 等）必须给 `Interface` 传第 4 个参数 `outParams`（`Map<String,int[]>`，方向用 `AidlParcelCodec.DIR_IN/DIR_OUT/DIR_INOUT`），否则解码错位整条 hook 静默失效。
- mirror 用法：`RefObject`、`Singleton.get.call(obj)`、`RefStaticMethod`；包在 `Bcore/android-mirror/.../mirror/android/...`。- mirror 用法：`RefObject`、`Singleton.get.call(obj)`、`RefStaticMethod`；包在 `Bcore/android-mirror/.../mirror/android/...`。

### 3.3 硬规则：`java.lang.reflect.Proxy` + ART CheckJNI（最重要的一条）

**现象**

```
JNI DETECTED ERROR IN APPLICATION: the return type of CallIntMethodV does not match
int android.app.IActivityManager.getLaunchedFromUid(android.os.IBinder)
    in call to CallIntMethodV
    from int com.ola.star.codez.jni.X.r(java.lang.String, int)
```

之后必跟 `Runtime aborting...` → SIGABRT / SIGSEGV（第二段栈常在 `libvmpreload.so`
`box_io_hooked_execve`）。

**根因（ART 固有行为，不是我们的 bug）**

`Proxy` 生成类的 `ArtMethod`：
1. `dex_method_index` 来自**接口**所在 dex（framework）；
2. 但 `ClassLinker::CreateProxyClass` 把代理类的 `SetDexCache()` 设为
   **`java.lang.reflect.Proxy` 自己的 dex cache**（core-oj）；
3. `ArtMethod::GetShorty()` → `GetDexCache()->GetDexFile()->GetMethodShorty(dex_method_index)`，
   **不 unwrap proxy** → 索引到无关方法 → shorty 首字符不是 `I` → `CheckMethodAndSig`
   在**调用进入 Java 之前** abort；
4. 而 abort 文案里的 `PrettyMethod()` 会 `GetInterfaceMethodIfProxy()` 解包，所以打印出
   **正确**的 `int getLaunchedFromUid(...)`，日志看起来自相矛盾。

源码依据：`.tmp/aosp/{check_jni.cc,class_linker16.cc,art_method-inl16.h,art_method16.cc,proxy.cc}`。

**硬规则**

1. **绝不要**把 `java.lang.reflect.Proxy` 形式的接口对象交给 native/JNI 调用方：包括写进
   `IActivityManagerSingleton`、`ServiceManager.sCache`、`queryLocalInterface()` 的返回值，
   或当作 AIDL 接口参数/字段跨进程/跨 JNI 传递（`asBinder()` 是真 binder，但对象本身是 Proxy 壳）。
2. 系统 AIDL 接口的正确代理：给 native/系统一个**dex 定义的真实类** ——
   `Xxx$Stub.asInterface(new Binder(...))`（或 `new Xxx$Stub.Proxy(binder)`），hook 放在自建
   Binder 的 `onTransact` 里。
3. 只有「纯 Java 调用方、且不会被 native 反射调用」的路径才可用 Java Proxy。
4. 判定同类问题：日志出现 `the return type of CallXxxMethodV does not match`；换服务即换 `Xxx`。

**修复模板（已落地，`0.9.35-W` 起，`2026-12` 全量完成）**

- **根本解**：`java.lang.reflect.Proxy` 那条路线**整个删除了**。现在唯一路线是 native binder
  拦截（`jni/binder/`，见 §4.10）：inline hook `IPCThreadState::transact`，命中登记描述符的
  事务在进驱动之前就地完成并返回 `NO_ERROR`。**整条链路上没有任何 Proxy 对象**，因此
  §3.3 的 CheckJNI abort 从根上消失，也没有 `sCache`/单例字段被替换。
- 历史上用过的「真实 `Stub$Proxy` 包裹桥」——`InvocationBridgeBinder`（配合
  `ClassInvocationStub.createProxyInvocation` 与 `ActivityManagerStub` 的覆写）——
  已经**随迁移全部删除**。它存在的唯一理由就是绕开 reflect.Proxy，现在不需要了。
- 若今后发现新的跨 JNI 路径必须给 native 一个 binder 代理：用
  `Xxx.Stub.asInterface(new Binder(...))`（真实 `Stub$Proxy`），不要用 `Proxy.newProxyInstance`。

### 3.4 Binder 编解码约定（写桥接 / binder hook 时必读）

- AIDL `writeTypedObject` = presence `int`(0/1) + `writeToParcel`；`writeTypedList` 同理逐项。
  `Parcel.writeBundle` 是**长度前缀**（null → `writeInt(-1)`），与 typed-object 不同。
  **漏掉 presence 位是这批 bug 的头号来源**（`0.9.4-W` 的 pm 解不出虚拟应用就是它，见 §5.7I）。
- `writeInterfaceToken` / `enforceInterface` 是 **native**；`Parcel::writeInterfaceToken` 在非 RPC 事务里
  先写 **3 个 int32**（StrictModePolicy、calling WorkSource uid、`kHeader=B_PACK_CHARS('S','Y','S','T')`），
  之后才是 `writeString16(描述符)`。只 `readString()` 会错 12 字节 —— 这是已删除的
  `BinderInvocationStubX.parseParamsFromParcel` 的历史 bug。
- 拦在**调用方** `transact()` 上时 `data` 的数据指针停在**末尾**（参数已全部写完），
  必须 `setDataPosition(0)` 回到开头才能解析，读完还原成进入时的位置再转发。
- 返回值回写按**方法声明类型**，不是运行时类型：`void` 不写；boolean/int/long/float/double 直写；
  String→`writeString`；IBinder→`writeStrongBinder`；IInterface→`writeStrongBinder(asBinder())`；
  `List<String>`→`writeStringList`，其它 List→`writeTypedList`；Parcelable（`Intent`/`ComponentName`/
  `ContentProviderHolder`/`ParceledListSlice`）→presence+`writeToParcel`；其余 `writeValue`。
- 参数解码按**声明参数类型**；接口类型走 `$Stub.asInterface(readStrongBinder())`。
- Parcelable 反射解码一律走公开的 `Parcelable.Creator` 接口（匿名 Creator 实现类不可访问）。
- **AIDL 泛型 `Map<K,V>` 不是 `Parcel.writeMap/readHashMap`**（`.tmp/ap/aidl_to_java_qpr2.cpp` 的 Map 分支）：生成代码写的是 `writeInt(size)`（null → `-1`） + 逐项 `writeString(key)` + **value 按它自己的声明类型**编码（String → `writeString`、Parcelable → `writeTypedObject` …），没有任何 `writeValue` 的类型 tag；读侧对称 `readInt + readString + 按 V 类型 read`。只有**裸 `Map`**（解析不出泛型实参）才走 `writeMap/readHashMap`。`notifyDexLoad` 的 `Map<String,String> classLoaderContextMap` 之前一直 `AidlParcelCodec: cannot decode args of notifyDexLoad, fallback to forward`，就是 codec 按 `readHashMap` 解导致的。现在 `AidlParcelCodec.readMap/writeMap` 按泛型分支处理。
- **AIDL `CharSequence` 不是 `writeString/readString`**：生成代码写 `writeInt(1) + TextUtils.writeToParcel(cs, parcel, flag)`（null 写 `writeInt(0)`），读侧是 `readTypedObject(TextUtils.CHAR_SEQUENCE_CREATOR)`；`TextUtils` 格式内部还有 kind int / span 列表，按 String 读必然错位。`enqueueTextToast`、`showBootMessage`、`setHarmfulAppWarning`/`getHarmfulAppWarning` 都带 CharSequence，之前解码/回写全错。**注意 `writeResult` 的 CharSequence 返回值 / `writeOutArg` 的 CharSequence out 参数也要用这个格式**，且非 null 时 flag 传 `PARCELABLE_WRITE_RETURN_VALUE`。

### 3.5 服务 hook 现状 / 死代码

**`IActivityManager` vs `IActivityTaskManager`**（Android 12 → 16 大迁移，AIDL 见 `.tmp/aosp/IActivityManager16.aidl`）
- `getContentProvider`、`startService`/`stopService`/`bindService`/`bindServiceInstance`/`unbindService`、
  `broadcastIntent(-WithFeature)`、`registerReceiver(-WithFeature)`/`unregisterReceiver`、
  `getIntentSender(-WithFeature)`/`sendIntentSender`、`peekService`/`publishService`、
  `getRunningAppProcesses`/`getServices`/`getCurrentUser`/`isUserRunning`、`grantUriPermission`、
  `finishActivity`、`getHistoricalProcessExitReasons`、`getLaunchedFromUid`（**本项目不需要 hook**：
  访客与宿主同 uid，系统返回的就是 `Process.myUid()`）。
- `startActivities`/`getCallingPackage`/`getCallingActivity`/`activityResumed`/`activityDestroyed`/
  `setTaskDescription`/`shouldUpRecreateTask`/`startNextMatchingActivity`/`getPackageForToken` 等
  已**迁到 `IActivityTaskManager`** —— 留在 `ActivityManagerStub` 里挂的 `CommonStub` Hook 是**死代码**
  （ATMS 那份才生效）。

**ContentProvider 链**
- `getContentProvider` 的返回值会被 `ContentProviderHolder` 序列化：Java wrapper Proxy 在 Parcel 里
  只剩底层 binder → 新增 `proxies/context/providers/ProviderCallBridge.java`，只接管
  `IContentProvider.call` 事务，把 settings 的 `call` 回到 `SettingsProviderStub` 的虚拟读写；
  `SettingsProviderStub.invoke` 的 `asBinder` 分支改为 `ProviderCallBridge.wrap(base.asBinder(), this)`。
- **Android 16 的 framework 已没有 `android.content.IContentProvider$Stub`**（`Class.forName` 抛
  `ClassNotFoundException`）。事务号改读接口自己的 `IContentProvider.CALL_TRANSACTION`（= 21，
  即 `FIRST_CALL_TRANSACTION + 20`），取不到时用该值兜底。
- `call` 真正走 binder 的签名首参是 `AttributionSource`（5 参）；首参 String 的 4 参重载不是事务编码。
- Android 16 的 `ContentProviderProxy.call` 对 AttributionSource 直接 `writeToParcel`、对 Bundle
  直接 `writeBundle`（**均无 presence 位**），返回值也按 `writeBundle`；旧版本可能用
  `writeTypedObject`（带 presence 位）→ 桥接把「Parcelable 带不带 presence」与「Bundle 带不带」
  当两个独立 bit，四种组合各试一次，只有 `dataPosition()==dataSize()` 才接管。
- **坑**：同进程桥接是本地 Binder，`Binder.transact()` 直接回调 `onTransact()` 不置
  `sIsHandlingBinderTransaction` → `AttributionSource$1.createFromParcel` 必抛
  `SecurityException: AttributionSource should be unparceled during a binder transaction...`。
  解法：读 `AttributionSourceState`（public AIDL 类，其 CREATOR 无此校验）再走
  `public AttributionSource(AttributionSourceState)` 构造；uid/包名随后由 `replaceAttributionSource` 改写。
- `ContentProviderDelegate` 只有静态方法（`update`/`init`/`clearSettingProvider`）。
  provider 包装从 `new ContentProviderStub().wrapper(...)`（旧 `ClassInvocationStub`/reflect.Proxy）
  改为 `ContentProviderStub.wrap(IInterface, String)` / `SettingsProviderStub.wrap(...)`（真实
  Binder 外壳 `ProviderCallBridge`），去重判定用 `ContentProviderStub.isWrapped(iInterface)`。

**通用坑**
- **编译坑**：`UserHandle.getUserId(int)` 是 `@hide`，android.jar 里没有（`找不到符号`）。
  取 user id 一律走 `BUserHandle.getUserId(Process.myUid())`（`box-share/.../server/user/BUserHandle.java`）。
- **广播 userId 越权**：访客 `sendBroadcastAsUser(..., user 1)` 时真正执行 Binder 调用的是宿主
  （uid `u0a205`, user 0）→ `Permission Denial: ... asks to run as user 1 but is calling from uid
  u0a205; this requires INTERACT_ACROSS_USERS_FULL`，每毫秒刷一条。
  修法：`MethodParameterUtils.replaceBroadcastUserId(Object[] args)`(:85) 取 `args.length - 1`
  （两种广播的 `int userId` 都在最后），是 `Integer` 就收敛到 `BUserHandle.getUserId(Process.myUid())`，
  在 `BroadcastIntent.hook` 里 `method.invoke` 之前调用。
  ⚠️ 不要和 `replaceLastUserId`(:64) 混用：后者只在「值 == `BClient.getUid()`」时替换。
- `MethodParameterUtils` 已有可复用工具：`replaceFirstAppPkg`(:32)、`replaceLastUserId`(:64)、
  `replaceBroadcastUserId`(:85)、`replaceGuestCallingPackage(Object[])`(:159) 与
  `(Method, Object[])`(:169)（后者只处理签名里声明为 `String` 的位置）。

**`INotificationManager`：两套语义，混起来必崩**（`hook/proxies/notification/NotificationManagerStub.java`）

1. **渠道/分组读写全部走 BlackBox 自己的服务端存储**（`BNotificationManagerService`），**绝不落到真实
   NotificationManagerService**；只有 toast/zen/policy 一类留在真实服务上，用
   `ReplaceCallingPkgMethodHook` 把包名换成宿主。
2. **服务端存储的桶 key 是「访客包名」**（`packageName + "#" + userId`，写入时取调用进程的
   `ProcessRecord.getPackageName()`），而 AIDL 里的 `callingPkg` 常常是 `Context#getOpPackageName()`
   —— 它已被 `ContextFixer` 改写成**宿主包名**。所以 `getNotificationChannels(callingPkg, targetPkg, userId)`
   不能直接拿 `args[0]` 当桶 key，必须先挑「已安装的访客包名」：
   `NotificationManagerStub.resolveGuestPackage(Object[])`。
3. **`getNotificationChannelGroupsWithoutChannels(String pkg)` 是 Android 16 新增的 IpcDataCache 专用接口**
   （`NotificationManager$2.apply`）。以前没 hook → 带访客包名落到真实服务 → `checkCallerIsSameApp` 抛
   `SecurityException: Package <guest> is not owned by uid <host>`，崩在 `QQ_COMMON` 线程
   （`NotificationHandler.<init>`），访客进程直接被杀。**客户端升级到走缓存分支后，任何没 hook 的
   `...WithoutChannels` 都是必崩点**，加新 hook 前先数 AIDL 里有几个变体。
   该接口约定「只回分组头、不带渠道」（客户端随后按 groupId 从渠道缓存挂回来），而服务端
   `handleNotificationGroup` 存的是带 `mChannels` 的分组；返回前要用
   `mirror.android.app.NotificationChannelGroup.mChannels` 清空渠道（`setChannels` 是 @hide），否则挂两遍。
4. `createNotificationChannels`/`createNotificationChannelGroups` 的第二个参数在 Android 11+ 是
   **`ParceledListSlice` 而不是 `List`**，`arg instanceof List` 永远 false → 必须
   `ParceledListSliceCompat.getList(arg)` 解包。**不解包 = 渠道/分组创建被静默丢弃，没有任何报错。**
5. `getConversationNotificationChannel(callingPkg, userId, pkg, channelId, returnParent, conversationId)`
   的渠道 id 是 **args[3]**，不是最后一个 String（最后一个是 conversationId）；服务端用
   `canNotifyAsPackage` 判定，访客调用必抛 `Pkg <guest> cannot read channels for ...`，
   已在客户端降级成普通渠道查询。

**守卫分三类，处理方式不同**（逐个到 `.tmp/nmaosp/NMS16.java` 核过）：

| 守卫 | 能否换包名 | 处理 |
|---|---|---|
| `checkCallerIsSameApp` / `checkCallerIsSystemOrSameApp(pkg)` | 能 | `ReplaceCallingPkgHook` |
| `checkCallerIsSystem()` / `enforceSystemOrSystemUI()` / `checkCallerIsSystemOrSystemUiOrShell()` | **不能，只认 system** | `FixedHook(name, result)` 给类型正确的默认值 |
| `enforcePolicyAccess(pkg\|uid, method)`（`.tmp/nmaosp/NMS16.java:6459/6490`） | **不能，先查 `MANAGE_NOTIFICATIONS` 权限再查 condition provider** | `FixedHook` 成空状态 |

- 第 2 类的典型：`getActiveNotifications*`（还叠加 `ACCESS_NOTIFICATIONS` 签名权限 + appops）、
  `getHistoricalNotifications*`、`canShowBadge`/`setShowBadge`/`isImportanceLocked`、`clearData`、
  `setHideSilentStatusIcons`、`silenceNotificationSound`、`deleteNotificationHistoryItem`、
  `getEnabledNotificationListeners*`、`getAllowedAssistantAdjustments`、`get*NotificationAssistant`、
  `getNumNotificationChannelsForPackage`/`getDeletedChannelCount`/`getBlockedChannelCount`/
  `onlyHasDefaultChannel`（用 `CountChannelsHook` 实测服务端存储数量）、`getRuleInstanceCount`、
  `matchesCallFilter`、`isInCall`、`getZenModeConfig`、`getDefaultZenPolicy`。
  同类还有一整批启动期探测接口（QQ/TIM 成片调用，**任何一次未捕获的 SecurityException 都杀进程**）：
  `hasSentValidMsg` / `isInInvalidMsgState` / `hasUserDemotedInvalidMsgApp` / `setInvalidMsgAppDemoted` /
  `hasSentValidBubble` / `allowAssistantAdjustment` / `disallowAssistantAdjustment` / `setBubblesAllowed` /
  `areBubblesEnabled` / `isPermissionFixed` / `setNotificationPolicyAccessGrantedForUser` /
  `getAllowedNotificationAssistantForUser` / `setNASMigrationDoneAndResetDefault` /
  `isSystemConditionProviderEnabled` / `cleanUpCallersAfter` / `getEffectsSuppressor` /
  `unlockNotificationChannel` / `unlockAllNotificationChannels` / `getPackagesBypassingDnd` /
  `getNotificationHistory`。
  **返回值类型必须对得上**：`removeAutomaticZenRules` 返回 boolean（给 null 会在访客侧自动拆箱 NPE）；
  `getAutomaticZenRuleState` 返回 int；集合类返回 `emptyParceledListSlice()` 而非 null（客户端普遍
  直接 `.getList()`）。
- 第 3 类的勿扰/自动规则整族（`get`/`setAutomaticZenRule*`、`getAutomaticZenRules`、
  `setInterruptionFilter`、`setNotificationPolicy`、`setNotificationPolicyAccessGranted`、`setZenMode`、
  `setManualZenRuleDeviceEffects`）统一 `FixedHook`，**不要**再注册同名
  `ReplaceCallingPkgHook`——`hooks.put` 是 `Map.put`，后注册静默覆盖先注册的
  （踩过：`setNotificationPolicy` 等 4 个名字重复注册）。
- 监听器/条件提供者那族参数是 `ComponentName` 而非包名：`checkCallerIsSystemOrSameApp(component.getPackageName())`
  → `ReplaceComponentPkgHook` 换组件包名（`isNotificationListenerAccessGranted` /
  `isNotificationAssistantAccessGranted`）；但 `setNotificationListenerAccessGranted*` 换完包名还要过
  `checkNotificationListenerAccess()`（`MANAGE_NOTIFICATION_LISTENERS` 签名权限）或
  `INTERACT_ACROSS_USERS`，`requestBind*` 换完会去改**宿主**的监听器状态 → 这几类直接
  `FixedHook` 成 null 空操作。
- 其余同样抛「not owned by uid」的入口（都是 `checkCallerIsSameApp(pkg)`）：`isPackagePaused` /
  `areBubblesAllowed` / `shouldHideSilentStatusIcons` / `setNotificationDelegate` /
  `getNotificationDelegate` / `canNotifyAsPackage` / `getPackageImportance` / `canBePromoted` /
  `getAppActiveNotifications`，全部 `ReplaceCallingPkgHook`（`getAppActiveNotifications` 用
  `AppActiveNotificationsHook`）；`getBubblePreferenceForPackage(String pkg,int uid)` 用
  `UidAndPackageHook`。

### 3.6 插件系统（`box-share/.../share/plugins/` + `plugins/` 源码目录）

**七个类构成全部 ABI**，都在 `Bcore/box-share/src/main/java/xin/micro/blackbox/share/plugins/`：

| 类 | 关键成员 |
|---|---|
| `BlackBoxPlugin` | `boolean onLoad(PluginApi api)` + `default void onEvent(PluginEvent, Object...)` |
| `PluginApi` | `getPluginId/ getPluginDir / getPluginDataDir / getVirtualRoot / getHostContext / getProcessType / isMainProcess / isClientProcess / isServerProcess / getHostPackageName / getDescriptor / registerUi` |
| `PluginDescriptor` | `apiVersion,id,name,description,versionCode,dex,clientEntryClass,mainEntryClass,serviceEntryClass` + `enabled`；`getEntryClass(ProcessType)` / `hasAnyEntry()` / `describeEntries()` |
| `PluginEvent` | 七个事件（见下表） |
| `PluginManager` | 安装 / 启停 / files→cache 同步 / 解压 / 反射加载 / 派发 / 界面注册表 |
| `PluginUiPage` | `getTitle(Context)` / `createView(Activity)` / `default onAttachHost(PluginHost)` |
| `PluginHost` | `pickFile(String, FilePickCallback)` / `toast(CharSequence)` |

> ABI 从 `box-client/.../client/plugins/` 搬到 `box-share` 的原因：加载点从
> `ClientMain` 下移到 `ProcessCore.init()`，而 `ProcessCore` 在 box-share 里，反向依赖不可能。
> `box-client` 现在只保留事件**派发**（`BClient`）。

- **`API_VERSION = 2` 是硬校验**：`boxplugin.json` 的 `apiVersion != 2` 直接拒绝加载。
  **api 1 已不兼容**（老字段 `mainClass`、老签名 `onLoad(File)` 都已删除）。
- **六个必填字段**（`readDescriptor`）：`apiVersion`、`id`、`name`、`description`、`versionCode`、`dex`；
  外加三个**可空**入口 `clientEntryClass` / `mainEntryClass` / `serviceEntryClass`，**至少一个非空**。
  少一个必填、类型不对或三个入口全空都抛 `IOException`，插件被静默忽略（`Ignoring invalid plugin archive`）。
- **三进程入口**：宿主按当前 `ProcessType` 只 `loadClass` 对应的那一个，其余入口在本进程里根本不解析。
  | 字段 | `ProcessType` | 用途 |
  |---|---|---|
  | `clientEntryClass` | `BAppClient`（`:pN`） | hook 访客，绝大多数插件只用这个 |
  | `mainEntryClass` | `Main` | 唯一有 UI 的进程：`registerUi(...)`、读写配置 |
  | `serviceEntryClass` | `Server`（`:black`） | 参与系统服务代理 / 进程管理才需要 |
  同一个插件在不同进程是**不同对象**，静态状态不共享，跨进程共享必须落盘（`getPluginDataDir()`）。
- **`id` 必须等于 zip 文件名**（`if (!expectedId.equals(id) ...)`），`isValidId` = `[A-Za-z][A-Za-z0-9_.-]*`。
  改 `boxplugin.json` 的 id 忘了改产物名是最常见的手工错误。
- **加载点只有一个：`ProcessCore.init(Context)`**（`ProcessCore` 里有私有 `loadPlugins(Context)`）：
  | `ProcessType` | 行为 |
  |---|---|
  | `Main` | 先 `PluginManager.syncInstalledPlugins(context)`，再 `loadPluginsFor(context, Main)` |
  | `Server` | 直接 `loadPluginsFor(context, Server)` |
  | `BAppClient` | **只记 `pendingClientLoadContext`**，等第一次 `dispatchEvent` 时 `ensureClientPluginsLoaded()` 才加载 |
  BAppClient 必须延迟：`ProcessCore.init()` 在 `ClientMain.init()` 的 `VMCore.load()` **之前**跑，
  那时 `libvmcore` 还没加载，插件里的 `LSPlantHook` / `DexKitCompat` 会 `UnsatisfiedLinkError`。
  加载完再按 type 派发 `ON_MAIN_PROCESS_INIT` / `ON_SERVICE_INIT`（BAppClient 的 `ON_CLIENT_INIT` 由
  `BClient.initProcess` 派发）。
- **`loadPluginsFor` 里 `getEntryClass(type) == null` 是安静 `continue`**，不是错误：本进程没声明入口是
  正常情况，打日志会淹没真正的问题。
- 目录：安装包放 `context.getFilesDir()/plugins/<id>.zip`；运行期从
  `BEnvironmentX.PrivateRoot.Cache.getDir()/plugins/*.zip` 读、解压到 `<cache>/<id>`，
  `syncInstalledPlugins` 负责 files→cache 的同步与孤儿清理。`importPlugin` **先写
  `<id>.zip.importing` 再改名**，避免半个 zip 被当成合法插件。
  **持久化目录是 `<cache>/plugin-data/<id>/`**（`PluginManager.getPluginDataDir(id)` / `PluginApi.getPluginDataDir()`），
  与解压目录 `<cache>/<id>` 分开：**解压目录每次插件升级都会删掉重建，不能往那里写配置**。
- 加载：`DexClassLoader(dex, <pluginDir>/odex, nativePath, BlackBoxPlugin.class.getClassLoader())`
  → `loadClass(entryClassName)` → `isAssignableFrom` 校验 → `onLoad(api)`；返回 `false` 即放弃
  （`Plugin declined loading`），**没有重试**。dex 与 `lib/**.so` 在加载前被 chmod 成只读。
- **启用 / 禁用 = 改文件名**（`DISABLED_SUFFIX = ".disable"`，public）：禁用即
  `<id>.zip` → `<id>.zip.disable`，启用反向改名。**没有状态文件**，状态一律由文件名推导。
  - `getInstalledPlugins` 两种后缀都扫，`PluginDescriptor.enabled` 由文件名决定 → UI 能列出被禁用的；
  - `loadPlugins` 只扫 `.zip`，禁用插件天然不加载；
  - `syncInstalledPlugins` 不把 `.zip.disable` 同步进 cache，且清理循环会删掉它残留的 cache 副本与
    解压目录 —— 这就是「禁用后重启虚拟应用即不生效」的实现点；
  - 禁用前已在运行的进程不会卸载。
- 宿主侧 UI：`app/.../view/plugins/PluginManagerActivity`（`RecyclerView` + `PluginAdapter` +
  `item_plugin.xml`，右侧 `SwitchCompat` 启停、点击进入插件界面、长按删除）；
  插件界面由 `app/.../view/plugins/PluginUiActivity`（`implements PluginHost`）承载 —— 插件 zip 里
  **只有 classes.dex，没有 res / Activity 清单项**，所以插件 UI 必须是纯代码 View。
- 事件（`PluginEvent`）：

  | 事件 | 派发点 | args |
  |---|---|---|
  | `ON_MAIN_PROCESS_INIT` | `ProcessCore.loadPlugins`（Main） | `[0]` `Context` |
  | `ON_SERVICE_INIT` | `ProcessCore.loadPlugins`（Server） | `[0]` `Context` |
  | `ON_CLIENT_INIT` | `BClient.initProcess` 尾部 | `[0]` `ClientConfig` |
  | `ON_CLIENT_BIND_APPLICATION` | `BClient.bindApplication(pkg, proc)` 第一行 | `[0]` packageName、`[1]` processName |
  | `BEFORE_APPLICATION_CREATE` | `BClient.handleBindApplication`，`logGuestApkState` 之后、`LoadedApk.makeApplication` **之前** | `[0]`、`[1]`、`[2]` 访客 `ClassLoader`、`[3]` 访客 `ApplicationInfo` |
  | `AFTER_APPLICATION_CREATE` | 访客 `Application` 创建之后 | `[0]`、`[1]`、`[2]` 访客 `Application` |

  **`BEFORE_APPLICATION_CREATE` 是插件装 Xposed 类框架的唯一正确时机**：晚于 `makeApplication` 就会
  错过访客 `Application` 的 `attachBaseContext`，典型表现是「模块日志有、hook 不生效」。
  插件要 `Class.forName` 访客类必须用 `[2]` 那个 `ClassLoader`（插件自己的父加载器是宿主的，
  看不到访客 APK）。`onEvent` **不在主线程**（随 hook 点走），插件自己做线程切换；
  单个插件抛异常只被 catch 记日志；`dispatchEvent` 是唯一入口。
- **插件没有 unload**：`LOADED_PLUGINS` 只增不减，`removePlugin` 只删磁盘文件，已加载的类留在进程里
  直到退出。插件的静态状态要自己保证幂等。
- DexKit 在插件里用：`System.loadLibrary("dexkit")` 必须显式调（`DexKitCompat` 已封装），
  bridge 很贵，按需开、用完关、结果缓存。

**命令行控制入口（`app/.../ControlApiReceiver`）**

不走界面、纯 shell 驱动插件管理的广播入口：

```
adb shell am broadcast \
  -n xin.micro.blackboxa64/xin.micro.blackboxa.ControlApiReceiver \
  -a xin.micro.blackboxa64.API_CALL \
  --es cmd "install_plugin" --es path "/sdcard/Download/kirito.zip"
```

> **`-n` 必须写类的全限定名，不能用 `.ControlApiReceiver` 简写。** 本工程
> `applicationId = xin.micro.blackboxa64` 而 `namespace = xin.micro.blackboxa`，两者不同；
> `ComponentName.unflattenFromString` 把 `pkg/.Cls` 展开成 `pkg + ".Cls"`，于是简写会变成
> `xin.micro.blackboxa64.ControlApiReceiver` —— **这个类不存在**。AMS 不报错，只产生一条
> `terminalCount=0` 的广播记录，命令行照常打印 `Broadcast completed: result=0`（无 data），
> 与「接收者没匹配上」的表现完全一致。这是 2026-12 实际踩到的坑，排查时先看 `cmd=help`
> 返回的 `component` 字段（运行时用 `getPackageName() + "/" + class.getName()` 拼的）。

- `cmd`：`install_plugin` / `remove_plugin` / `enable_plugin` / `disable_plugin` /
  `set_plugin_enabled`（配 `--ez enabled`）/ `list_plugins` / `ping` / `help`（缺省即 help）。
- **`ping` 是故障分界线**：只回 `process`/`pid`/`package`/`ordered`/`sdk`/`time`/`stateDir`，
  完全不碰 `PluginManager`。`ping` 都不回就说明广播/进程层面坏了，与插件无关。
- **鉴权靠清单**：`<receiver android:permission="android.permission.DUMP">`。AMS 在
  `BroadcastQueue` 的 `checkComponentPermission` 里用该属性校验**发送方**，而 DUMP 是
  `signature|privileged|development`（shell 在 Shell.apk 里持有），所以只有 adb shell / root /
  system 发得进来，普通应用被静默丢弃（命令里不判 uid）。
- **结果回显**：`am broadcast` 恒为有序广播（`ActivityManagerShellCommand.runSendBroadcast`
  写死 `ordered=true` 且 `waitForFinish()`），命令里 `goAsync()` 把 IO 挪到单线程池后
  `setResultCode`/`setResultData`，命令行直接打印
  `Broadcast completed: result=0, data="{\"ok\":true,...}"`；`result=0` 成功 / `1` 失败，
  `data` 恒为 JSON。**`setResult*` 前必须 `isOrderedBroadcast()` 判定**，否则
  `checkSynchronousHint` 抛 RuntimeException。
- **`path` 处理**：绝对路径用 `Uri.fromFile` 包一层（`PluginManager` 走
  `ContentResolver.openInputStream`，file scheme 直通 `FileInputStream`，不跨进程所以不会
  `FileUriExposedException`）；`content://` / `file://` 原样传。`/sdcard` 上的文件需要
  `MANAGE_EXTERNAL_STORAGE`，`canRead()` 为 false 时返回可读的错误提示。
- **`id` 可选覆盖**：插件 ID 本来由 zip 文件名推导，脚本手里的文件名常不合规
  （`download.zip`）。传 `--es id <合法 ID>` 时先拷成 `<cache>/control-api/<id>.zip` 再交给
  `PluginManager.importPlugin`，用完删除中转副本。
- 与 `PluginManagerActivity` 走的是同一套 `PluginManager` API，**不新增任何写盘逻辑**；
  因此「装完要等虚拟应用下次启动才生效」「没有 unload」等语义完全一致。

**为什么必须落盘（`ControlApiStore`）**

`am broadcast` 恒为有序广播，且 `resultTo != null` 时**零接收者也会入队**、收尾用默认
`resultCode=0` / `resultData=null`。于是下面四种完全不同的故障在命令行上是**同一个输出**
`Broadcast completed: result=0`（无 data），无法区分：

1. 接收者没匹配上（清单 / action / 包可见性）；
2. 进程冷启动超时，接收者没跑完就被收尾；
3. 接收者跑了但没写结果（异常被吞）；
4. 进程在 `onReceive` 之前就死了（`App.onCreate` 里引擎初始化抛异常）。

所以 `ControlApiReceiver` 把证据落到磁盘，目录 `control-api`（私有 `files/` 与
`getExternalFilesDir(null)` 各存一份，外部那份可直接 `adb pull`）：

| 文件 | 写入点 | 用途 |
|---|---|---|
| `last.json` | 每次命令结束（先落盘再 `setResult*`） | 最近一次 `result`/`time`/JSON |
| `history.log` | 同上，追加 | 命令流水 |
| `delivery.log` | `onReceive` 进入、`goAsync()` 之后 | 证明广播确实送达 |
| `startup.log` | `App.attachBaseContext` / `App.onCreate` | 进程初始化阶段与失败栈 |

三分法：`delivery.log` 无新行 + `startup.log` 无新行 ⇒ 进程没被拉起；
`delivery.log` 有新行 + `last.json` 未更新 ⇒ 广播到了但工作线程被打断；
`startup.log` 有异常栈 ⇒ 引擎初始化失败。

**第四种情况（不写盘也查得到）**：`dumpsys activity broadcasts | grep -A20 "cmd="` 里
广播记录若有 `terminalCount=0` 且**没有任何 receiver 条目**，说明在 enqueue 阶段就被丢了。
此时用 `dumpsys package <pkg>` 确认接收器确实注册（`name=` 是全限定名，`exported=true`，
`permission=android.permission.DUMP`）—— 若注册正常却 `terminalCount=0`，第一嫌疑就是
`-n` 里的类名写错（见上面的简写坑）。

**另一种「静默丢弃」：隐式广播被后台执行策略拦下。** 只写 `-a` 而不带 `-n` / `-p`
时（`component == null && package == null && 无 FLAG_RECEIVER_INCLUDE_BACKGROUND`），
`BroadcastQueue` 会走 `Background execution not allowed` 分支直接 skip（应用处于
cached / standby bucket 10 时 `getAppStartModeLOSP` 不返回 NORMAL）。同样只表现为
`result=0` 无 data。三种发法实测都可用：`-n <全限定组件>`（推荐，绕开一切策略）、
`-p <包名>`、或 `-f 0x01000000`（`FLAG_RECEIVER_INCLUDE_BACKGROUND`）。
注意别把 flag 值记错 —— 它和 `FLAG_RECEIVER_FROM_SHELL`（`0x00400000`）不是一个数。

**顺序是刻意的**：`publish()` 先 `ControlApiStore.recordResult` 再 `setResultCode`。命令行
超时或崩溃会丢掉 `data`，磁盘上的记录才是事后唯一证据。`App.onCreate` 的 `doCreate()`
失败时先 `recordStartupFailure` 落栈**再原样抛出**，崩溃行为与改动前一致。

> 早期版本的清单里**漏了** `android:permission`，与本文档描述不符；现已补上。

### 3.7 Xposed 支持（`plugins/plugin-xposed/`，**已插件化**）

以前是核心模块 `Bcore/box-xposed/`（被 `box-client` 以 `implementation` 依赖，唯一调用点是
`BClient.handleBindApplication` 里硬编码的 `XposedSupport.install(...)`）。现在它是**普通插件**
`:plugin-xposed`（`plugins/plugin-xposed/`，包名 `com.blackbox.plugin.xposed`），宿主**完全不知道
Xposed 存在**。完整文档见 `docs/struct/40-plugins/04-plugin-xposed.md`，这里只记读代码看不出来的部分。

**插件化改了什么**
- 两个入口：`clientEntryClass = com.blackbox.plugin.xposed.ClientEntry`（在
  `PluginEvent.BEFORE_APPLICATION_CREATE` 里调 `XposedSupport.install(...)`）、
  `mainEntryClass = com.blackbox.plugin.xposed.MainEntry`（`api.registerUi(new XposedUiPage(...))`）。
  **没有** `serviceEntryClass`。
- 宿主里所有 xposed 相关代码已删除：`box-client` / `app` 不再依赖它、`gradle/consumer-rules.pro`
  里 `xin.micro.blackbox.xposed.**` 与 `de.robv.android.xposed.**` 的 keep 段已删（插件不跑 R8）、
  `app/.../view/xposed/XposedManagerActivity` + `XposedModuleAdapter` + `item_xposed_module.xml` +
  `menu_main.xml` 的 `main_xposed` 全部删掉。管理界面现在是插件的 `XposedUiPage`（纯代码 View），
  由宿主通用 `PluginUiActivity` 承载。
- **代价**：插件没装 / 没启用 = **Xposed 完全没有**。这是插件化的本意。
- `de.robv.android.xposed.*` 包名**保持不变**（它是所有现成模块的编译期 ABI），文件搬到
  `plugins/plugin-xposed/src/main/java/de/robv/android/xposed/`。
- `XposedPaths` 改成**注入式**：`init(File pluginData, File virtual)` 由入口在 `onLoad` 里调，
  不再 import `BEnvironmentX`（插件只能用 `share.plugins` 这套 ABI）。

**路径与配置**
- `<virtual>/cache/plugin-data/xposed/`（`PluginApi.getPluginDataDir()`，`XposedPaths.root()`）。
  `config.json`、模块归档 `xxx.apk` 都在这一层；解压产物在 `lib/<id>/`（native）与 `odex/<id>/`
  （DexClassLoader），只在 chmod 只读失败时才用 `dex/<id>/`。整个宿主**共享一份**。
  **nativePath 只能包含本模块的 `lib/<id>`**，不能把共享的 `<root>/lib` 再拼进
  DexClassLoader 的 `librarySearchPath`：`<root>/lib/arm64-v8a/libplugin.so` 是历史布局，
  多个模块/旧版本会互相顶替同名 so（日志里的加载路径就是它），必须由 `lib/<id>/` 独占。
- **老目录 `<virtual>/cache/xposed/` 会被自动迁移**（`XposedPaths.migrateLegacy`：新目录还没有
  `config.json` 时把老目录的 `config.json` 与 `*.apk` 拷过来，失败静默），否则老用户升级后「模块全没了」。
- **config.json schema**：`{apiVersion:1, enabled:bool, modules:[{id, apk, enabled, scope}]}`。
  `id` 正则 `[A-Za-z][A-Za-z0-9_.-]*`、`apk` 必须匹配 `[A-Za-z0-9][A-Za-z0-9_.-]*\.apk`（防路径穿越），
  `apk` 缺省 = `<id>.apk`。**解析单条容错**：坏条目跳过并打日志，只有 JSON 语法错或
  `apiVersion != 1` 才整体停用；文件不存在 = `XposedConfig.empty()`，**永不抛异常**。
- **scope 语义（用户拍板）**：两维「访客包名 + 访客进程名」。`"all"` / `{"all":true}` / 省略
  三种写法等价于无约束；`packages`/`processes` 各自支持精确、`com.x.*` 前缀、`*`；`processes`
  还允许只写冒号后的段（`:remote` 或 `remote` 都能命中 `pkg:remote`）。
  两个列表都空时**视为 all**（不是「谁都不匹配」），这点容易写反。
- **模块 APK 的入口声明只有 `assets/xposed_init`**（一行一个类名，`#` 注释），与 Xposed 规范一致；
  不看 AndroidManifest 的 meta-data。

**LSPlant 与 hook 链**
- **DEVELOPER.md 的 lsplant 禁令现在没有例外**：`plugins/plugin-xposed/src/main/java/com/blackbox/plugin/xposed/hook/XposedHookEngine.java`
  是全项目唯一 import `xin.micro.blackbox.lsplant.*` 的地方（`de.robv.android.xposed.XposedBridge`
  只转调它），而它已经在插件里、不在宿主核心。以后换 hook 后端只改这一个文件。
  **不要在别处再 import lsplant。**
- **一个目标方法只能有一条 LSPlant hook**：引擎维护 `Member → 回调链`，第一次 hook 时装 LSPlant，
  后续只往链上加，链空了才 unhook。回调按 `priority` **降序**（`PRIORITY_HIGHEST=10000` 最先），
  同 priority 按注册顺序（不可变快照，调用期间不持锁，否则回调里再 hook 会死锁）。
- **依赖方向**：插件 → `{box-share, box-client, box-native}`（全部 `compileOnly`）。插件拿不到
  宿主内部类，所以包名/进程名由事件参数传入；`XSharedPreferences` 找模块配置时直接扫
  `<virtual>/data/user/*/<pkg>/shared_prefs/`，不走 `BEnvironmentX.PrivateRoot.Data.App`。
- **与真实 Xposed 的差异**：没有 zygote —— `handleLoadPackage` 是**每进程一次**（一个应用 N 个
  进程 = N 次）、`initZygote` 也是每进程一次且 `startsSystemServer` 恒 false；**资源替换未实现**
  （`IXposedHookInitPackageResources` 只做编译兼容，加载时打警告）；模块回调抛异常被**吞掉**并记日志，
  确保模块写错不带崩访客。
- **回调顺序与异常语义必须与 rovo89 的 `handleHookedMethod` 一致**（0.9.10-W 修正）：
  before 按 priority **降序**，after 按 before 的**逆序**（`while (--afterIdx >= 0)`），
  after 抛异常时回滚 `result`/`throwable` 到该回调执行前的值。
  **before 回调抛异常时原方法照常执行**（`XposedLog.e` + `param.clearResult()`），
  **不是**「按返回值默认值短路」。旧策略把模块的一次异常放大成访客崩溃：
  QAuxiliary xp51 兼容层在 before 里调 `getObjectExtra`/`setObjectExtra`，`XCallback.Param` 缺方法
  抛 `NoSuchMethodError` → `QFixApplication.attachBaseContext` 被整段跳过 → Application 没挂上
  base context → `QFixApplication.onCreate` NPE → `Unable to makeApplication`。
  `XposedHookEngine.defaultValue(Member)` 已随之删除，别再加回来。

**资源 API（`android.content.res.*`，`0.9.34-W`）**
- 模块按 api82 编译时 `android.content.res.XModuleResources` / `XResources` /
  `XResForwarder` / `android.app.AndroidAppHelper` 是**固定全限定名 ABI**，但它们不在
  boot classpath 里（Xposed 提供的，不是 Android 的），而模块父加载器只放行框架前缀、
  其余交给 BootClassLoader → 模块一 import 就 `NoClassDefFoundError`，**整个
  handleLoadPackage 失败、hook 数为 0**。真机踩到 VHax：
  `NoClassDefFoundError: Didn't find class "android.content.res.XModuleResources"`。
- 修法两处**缺一不可**：① `XposedFrameworkParentLoader.FRAMEWORK_PREFIXES` 加这 4 个
  **精确类名**，且 `isFrameworkClass` 要区分「`.` 结尾 = 包前缀用 startsWith」与
  「否则 = 精确类名用 equals」（精确类名用 startsWith 会把 `XModuleResourcesFoo` 也算进来）；
  **只放行到具体类，别放行整个 `android.content.res.`**（那里全是真 framework 类）；
  ② 插件里实现这几个类（`plugins/plugin-xposed/src/main/java/android/...`）。
  包名不能改 —— 同包还顺便解决了「`AssetManager` 构造器是包级私有 `@hide`」。
- **`XResources` 只是部分实现**：替换表 + 12 个取资源方法重写 + `getFakeResId` /
  `addResource` / `DrawableLoader` / `DimensionReplacement`；**`setSystemWideReplacement`
  是空实现**（要 zygote 换系统 Resources）、`hookLayout` 未实现。`XModuleResources`
  继承 `XResources`（对模块兼容，且多给 setReplacement），官方的 `XResourcesSuperClass`
  dummy 类不需要。
- **`handleInitPackageResources` 会被调用，但 `resparam.res` 恒为 null**（换不掉访客的
  Resources）。模块写 `resparam.res.setReplacement(...)` 会 NPE，加载时打警告说明。
- **`AndroidAppHelper` 只实现 `addActiveResource`/`getActiveResource`/`currentApplication`**；
  官方的 `currentActivityThread`/`currentPackageName` 等**故意不实现** —— 虚拟化环境里
  `ActivityThread` 看到的是宿主信息，照抄会给错答案。`currentApplication` 由 `ClientEntry`
  在 `AFTER_APPLICATION_CREATE` 里注入。
- `XModuleResources.createInstance` 里 `addAssetPath` 走反射，失败**只打日志返回空视图**，
  绝不抛 —— 抛了会打断整个 handleLoadPackage。

**api82 二进制签名（「模块装了但不生效」的头号原因）**
模块按官方 api82 jar 编译，调用点在链接期绑定签名，**返回类型对不上就是 `NoSuchMethodError`**。已核对：
`XposedBridge.XPOSED_BRIDGE_VERSION` = `public static final int` **82**；`getXposedVersion()` 返回 **int**
（曾错为 String）；`hookAllMethods` / `hookAllConstructors` 返回 **`Set<Unhook>`**（曾错为 int）；
`hookMethod(Member, XC_MethodHook)`；`invokeOriginalMethod(Member,Object,Object[])`（语义不完整、已
@Deprecated）；`deoptimizeMethod/Constructor` 存在但空实现。**`XC_MethodHook extends XCallback`**、
`IXUnhook<T>` 是**带类型参数的接口**（有 `getCallback()`）、`XC_LoadPackage.LoadPackageParam extends
XCallback.Param` —— 模块会 `param.getExtra()` / `param.getObjectExtra(k)` / `param.setObjectExtra(k,v)`，
这些类型/继承关系/方法签名缺一个就在链接期炸。
**`XCallback.Param` 是 api82 的完整实现**：`private Bundle extra` + `synchronized Bundle getExtra()`
（懒创建）+ `getObjectExtra(String)` / `setObjectExtra(String, Object)`（用 `SerializeWrapper implements
Serializable`，`serialVersionUID = 1L` 包装任意对象塞进 Bundle）。**注意 `Param` 在 api82 里不是泛型**，
`MethodHookParam extends XCallback.Param` 也不带类型实参 —— 曾写成泛型 `Param<T>` + `T getExtra()`，
擦除后签名是 `()Ljava/lang/Object;`，与官方 `()Landroid/os/Bundle;` 不符，QAuxiliary 一调就
`NoSuchMethodError`（真机踩到，见本节的崩溃链）。
框架自己的标识另开 `getFrameworkName()`（非 api82）。
- **`XposedHelpers.findAndHookMethod` 家族必须存在**（`findAndHookMethod(Class|String, ...)` /
  `findAndHookConstructor(...)`）：几乎每个模块第一行就是它；约定「参数类型在前、回调在最后」，
  最后一项必须是 `XC_MethodHook`。
- **`findMethodBestMatch` 遇到重载绝不能抛 "ambiguous"**（真机踩到）。模块调
  `XposedHelpers.callMethod(obj, "setAccessible", true)` 这类「只给值不给签名」的入口时必须按
  **实参可赋值性**挑重载：`AccessibleObject.setAccessible` 在 android.jar 里有**两个**重载
  （`(boolean)` 和静态 `(AccessibleObject[], boolean)`），旧「按名字判重载 → ambiguous」直接把模块
  所有 hook 挡掉（一次启动上百行 `NoSuchMethodError`）。正确做法：先按 Class 精确匹配，失败再沿
  继承链找「参数个数相同且每个实参能赋给形参」的第一个（含基本类型装箱匹配，`Boolean.class !=
  boolean.class` 最容易写错）。

**类加载器（真机踩过四轮）**
- **模块的加载器必须就是 `dalvik.system.DexClassLoader` 本身，不能写子类。**
  带 native 的模块（反作弊 / 加固类，如 `vhax_1.0.220`）会读
  `getClass().getClassLoader().getClass().getName()` 判断自己是否被私有加载器接管，
  一旦看到的不是标准类名就拒绝注册 native。表现极具迷惑性：`initZygote=1`、
  `handleLoadPackage` 干净返回、`XposedHookEngine.hookedMethodCount()` 增量为 0，
  模块自己的日志里是
  `Unsupported class loader: java.lang.Class<com.blackbox.plugin.xposed.loader.XposedModuleClassLoader>`
  （这行**不是**框架打的 —— 全仓库搜不到，是模块 native/Java 侧自己打的）。
  旧实现 `loader/XposedModuleClassLoader extends DexClassLoader` 已删除。
- **子优先靠「收紧父加载器」实现，不靠重写 `loadClass`**：
  `XposedFrameworkParentLoader extends ClassLoader`，父加载器取
  `ClassLoader.getSystemClassLoader().getParent()`（即 BootClassLoader），
  `loadClass` 只在命中 `de.robv.android.xposed.` / `xin.micro.blackbox.` /
  `com.blackbox.plugin.xposed.` / `org.apache.http.` 时转给宿主加载器，其余全部 `super`。
  于是模块自己的类天然优先 —— `DexClassLoader` 先问父、父拿不到再问自己的 dex。
- **副作用是修正而非损失**：宿主 APK 的类对模块完全不可见。真实 Xposed 里模块的父加载器
  就是 BootClassLoader，本来就看不到宿主；老实现写子优先，本质是在给「父加载器是宿主」
  这个错误前提打补丁。历史上的
  `NoSuchMethodError: No static method e(Ljava/lang/Object;Ljava/lang/String;)V
  in class Lkotlin/jvm/internal/Intrinsics (declaration appears in .../base.apk)`
  就是宿主那份 R8 过的 kotlin stdlib 遮蔽了模块自带的官方版；现在这条路径不存在。
  模块若依赖 okhttp / fastjson2 等第三方库，必须打进自己的 APK（Xposed 模块的常规做法）。
- **不能再引回 `getClassLoadingLock(name)` 或 `synchronized(this)`**（旧分片锁方案的坑，
  现已随之删除）：前者是 libcore 的 bootclasspath-only 方法，`android.jar` 里没有，AGP
  编译直接 `找不到符号`；后者在加载 A 触发加载 B 时全局互等。
- **`gradle/consumer-rules.pro` 必须 keep kotlin stdlib 的公开 API**（`kotlin.jvm.internal.**`、
  `kotlin.text.**`、`kotlin.collections.**`、`kotlinx.coroutines.**` 等）。模块既然看不到宿主 APK
  的类，就不可能再用到宿主那份 stdlib，所以这组 keep 目前是空转（保留成本为零，`-dontwarn **`
  也不会因此报错）；只有将来重新把 stdlib 引回宿主并需要框架自己调用时才真正起作用。
  **别据此以为宿主里有 kotlin**：宿主自身从 `0.8.16`（`8af4cf0`）起已不含 kotlin-stdlib。
- **模块加载器的类名会进日志排查**：模块没挂上 hook 时 `XposedSupport` 会打一行
  「模块可见的类加载器链：…」，第一项必须是 `dalvik.system.DexClassLoader`，后面是
  `XposedFrameworkParentLoader -> java.lang.BootClassLoader`。这一行就是对照模块自身
  `Unsupported class loader` 的证据。

**文件与入口的坑**
- **模块 APK 必须先去掉写位才能喂给 DexClassLoader**。ART 的 `DexFile.openDexFileNative` 一进来就
  `access(W_OK)`，可写就抛 `SecurityException: Writable dex file '…' is not allowed.`；从外部推/导入的
  APK 权限通常是 `0664`。两处处理：导入时 `chmod 0444`（`importModule`），运行期兜底
  `XposedModuleLoader.ensureReadableDex`（chmod 不生效就复制到 `<plugin-data>/dex/<id>/` 再加载）。
  **`dex/<id>/` 不能并到 `odex/<id>/`**：后者是 DexClassLoader 的 dex 输出目录，塞 `.apk` 会被 ART
  当待优化产物扫到。
- **解压 native 库的 EACCES 坑**：旧实现把 `.so` chmod 成 `0444` 后，下次 `new FileOutputStream(target)`
  直接 EACCES，且第一处异常会 `throw` 掉整个循环（一个无关的 `libandroidx.graphics.path.so` 失败
  就导致所有 native 库都没解出来）。现在：已有且大小一致就跳过 → 否则先 `delete()` 再写 →
  单个文件失败只记日志继续。**跳过条件必须是「大小 + CRC32（`extractedMatches`）都一致」**，
  只比大小会让模块升级后同尺寸的新 so 被旧文件顶替：Java 是新版、native 是旧版，在模块自己的
  混淆代码里固定偏移崩溃。
- **别用 `Bundle.getString()` 读 meta-data**：类型不符时它会调 `typeWarning` 打一条带完整调用栈的
  `W Bundle`，栈里全是本框架的类名，看起来像错误。改用 `Bundle.get()`。
- **`assets/xposed_init` 的解析要健壮**：去 UTF-8 BOM（Windows 记事本会写，不去掉第一个类名就带
  `\uFEFF` → ClassNotFoundException）、支持行尾 `#` 注释、粗校验类名形如 `a.b.C`（挡掉路径 / 空格 /
  `.java` 后缀）。缺 `classes.dex` 时不判无效但要在界面上标出来。

**日志与诊断**
- tag 统一 `BlackBoxXposed`（`XposedLog`），阶段前缀 `[config]`/`[scope]`/`[inspect]`/`[loader]`/
  `[hook]`/`[call]`，排查顺序就是日志顺序：配置没读到 → 作用域没命中 → APK 缺失 → 入口实例化失败 →
  `handleLoadPackage` 抛异常 → **新增 hook 目标 0 个**（最后这条最能区分「模块跑了但没挂上 hook」）。
  `XposedLog.describe(Throwable)` 打异常链（最内层原因才是真因），
  `XposedHookEngine.hookedMethodCount()` 看当前进程挂了多少目标。
- **CheckJNI 必须由插件主动关掉（`0.9.31-W` 新增，真机踩到的访客直接 SIGABRT）**：
  宿主 APK 是 debuggable 包 → AMS `ProcessList` 给进程 runtimeFlags 加
  `Zygote.DEBUG_ENABLE_CHECKJNI` → 访客进程带着 `-Xcheck:jni`。Xposed 模块的 native 代码
  普遍不是 CheckJNI-clean 的：VHax（`libsdhbd.so`）在 `handleLoadPackage` 里
  `CallVoidMethod` 调 `Throwable.initCause`（声明返回 `Throwable`），ART 的
  `CheckMethodAndSig` 在**进入 Java 之前** abort：
  `JNI DETECTED ERROR ... the return type of CallVoidMethodV does not match
  java.lang.Throwable java.lang.Throwable.initCause(java.lang.Throwable)` →
  `Fatal signal 6`。栈顶 `libart CheckJNI::CallMethodV`，Java 侧 `try/catch (Throwable)`
  接不住。落点：`plugins/plugin-xposed/src/main/cpp/check_jni.c`（`libxposed.so`，插件里
  **唯一** native 库）→ `art::JavaVMExt::SetCheckJniEnabled(false)`（符号
  `_ZN3art9JavaVMExt18SetCheckJniEnabledEb`；`JavaVMExt` 单继承 `JavaVM` 且 `JavaVM`
  只有 `functions` 一个成员，`GetJavaVM()` 的指针可直接当 `JavaVMExt*` 传），覆盖线程表里
  每个线程；兜底 `_ZN3art21GetJniNativeInterfaceEv` 换当前线程函数表。Java 侧
  `CheckJniSupport.disable(pluginDir)` 在 `ClientEntry.onLoad` 里调，**必须早于任何模块入口**。
  **符号解析用 xDL（`Bcore/box-native/xDL`，MIT，vendored 2.4.0）+ 桥接层
  `common/xdl-bridge.c`**（文档 `docs/struct/30-native/09-xdl.md`）。前两条路都是死路：
  ① `dlopen("libart.so")` —— libart 在 APEX，linker 按 classloader-namespace 拒绝
  （`W linker: ... is not accessible for the namespace: [name="clns-10", ...]`），
  绝对路径也不行；② 自己解析**内存里**的 `.dynsym` —— ART 用 hidden visibility，
  这些 C++ 内部符号不在 `.dynsym`，而在 `.symtab` / `.gnu_debugdata`，那两处只在
  **磁盘文件**里（`e_shoff` 指向文件尾部，那些页不属于任何 `PT_LOAD`，按内存读就是
  SIGSEGV）。xDL 的 `xdl_sym` 查 `.dynsym`、`xdl_dsym` 查 `.symtab`+`.gnu_debugdata`，
  按需 mmap 文件、必要时解 xz —— **这套逻辑不要手写**。
  **插件里的 xDL 必须编进 `libxposed.so` 自己**：`System.load(绝对路径)` 会给插件建
  独立命名空间，宿主的 `libvmcore.so` 不在里面，`xdl_*` 解析不到（同 plugin-kirito
  直接编 Dobby 的做法，路径 `../../../../../Bcore/box-native/xDL`）。
  `xdl_lzma.c` 是运行期从 `/system/lib64/liblzma.so` 取符号，插件**不需要** xz prefab。
  两条都失败时只记 ERROR + `XposedSupport` 打一条 `[loader]` 警告，不阻止加载。
  **别改成在 `XposedSupport.install` 里关**（那时 `handleLoadPackage` 已经要跑了）；
  **也别指望 `System.loadLibrary`**（插件 native 目录不在宿主搜索路径，只能
  `System.load(绝对路径)`）。
- **模块「加载完成」不等于「生效」**：入口全部抛异常时 `[hook] 新增 0 个` 以前也是 I 级日志、看着像成功。
  现在 0 个走 `stageError` 明确报「已装载但未生效」。
- **管理界面要显示模块 API 版本**：读 APK manifest 的 `xposedminversion`（`manage/XposedApkMetadata`，
  走 `PackageManager.getPackageArchiveInfo`，不加载代码），高于 82 标「可能加载失败」；同时显示
  「N 个入口 / native / classes.dex」诊断行，点击模块弹详情并可一键复制。

**管理界面（插件里的 `XposedUiPage`，不再是 `app` 的 Activity）**
- 宿主侧的 `XposedManagerActivity` **已删除**（连同 `menu_main.xml` 的 `main_xposed`、
  `item_xposed_module.xml`、`strings.xml` 的 `xposed_*`）。插件在主进程入口
  `api.registerUi(new XposedUiPage(...))` 注册，宿主用通用 `PluginUiActivity`（`implements PluginHost`）
  承载 —— 用户从插件列表点「进入」就到这里。
- `XposedUiPage` 是**纯代码 View**（`ScrollView` + `LinearLayout` + `Button` + `CheckBox` +
  `AlertDialog`），**只用 framework 控件**：插件 zip 里没有 res，也拿不到 appcompat 的
  `RecyclerView`/`SwitchCompat` 运行期保证。手势：**点击看详情、长按删除**、右侧 `CheckBox` 启停；
  详情弹框里「作用域」→ `ScopePickerDialog`（勾选列表 + 手动输入框，留空 = 全部应用），
  详情本身还会列出推荐应用的包名。文件选择走 `PluginHost.pickFile("*/*", callback)`，
  Toast 走 `PluginHost.toast(...)`。
- **列表行不显示 native .so 与 classes.dex 状态**：那是导入期的检查项，不是用户需要看的信息；
  `XposedModuleInspector` 只在 `classes.dex` 缺失时判模块无效（`Result` 只剩 entries/error）。
- **作用域列表必须来自虚拟树，不是设备安装列表**：作用域决定模块要不要进某个访客进程，
  访客只能是 BlackBox 里装过的应用；设备装了但没导入的应用永远不会出现在访客进程里，列出来
  只会让用户选到永不生效的条目。`manage/VirtualAppScanner` 因此直接扫 `<virtual>/data/app/<pkg>/`
  并要求 `package.conf` 存在 —— 与宿主 `Settings.scanPackage()` 同一判据。**不要改成
  `BPackageManager`**：它在 `box-client`，运行期依赖服务进程，界面在服务没起来时打开就会抛；
  而作用域只有包名一个维度，不需要按 userId 分组。显示名优先用 `getPackageArchiveInfo`
  读虚拟树里的 `base.apk`（**必须把 `sourceDir`/`publicSourceDir` 指向副本**，否则资源解析
  失败、`getApplicationLabel` 直接退回包名），再退回宿主同名包；系统应用是引用安装、
  没有 `base.apk` 副本，行上标「无副本」。
- **管理逻辑全在插件的 `manage/XposedModuleManager`**，`XposedUiPage` 不碰文件与 JSON。三条容易写错的约定：
  1. **启停只改 `modules[].enabled`，不改 APK 文件名**（用户拍板）。与插件系统
     `<id>.zip ↔ <id>.zip.disable` **相反**，照抄插件实现会写出运行期不认的孤儿文件。
  2. **编辑走 `XposedConfigJson`（JSONObject 原地改 + 固定键序输出 + tmp→rename 原子替换），
     不走 `XposedConfigParser`**：解析器会丢坏条目、也丢未知字段，用它做「读-改-写」等于管理界面
     点一次开关就把用户手写的配置抹掉。`toPrettyString` 自己序列化是因为 Android `JSONObject`
     底层 HashMap，`toString(2)` 每次进程键序都不同。
  3. **先落 APK 再写 config**（反了会留下「配置有、文件无」的条目，每次启动打 `apk missing`）；
     导入失败要同时删临时文件与 APK。`removeModule` 还要清 `lib/<id>`、`odex/<id>`、`dex/<id>`。
- **`app` / `box-client` 都不再有 `box-xposed` 依赖**：Xposed 是插件（`:plugin-xposed`），
  宿主里没有任何 xposed 包。`app` 也不需要它 —— 管理界面由插件通过 `PluginApi.registerUi` 注册。
- **`config.json` 损坏时管理界面弹框而不是显示空列表**：空列表会诱导用户重新导入、把原配置覆盖掉。
  `XposedUiPage` 用一个 `configErrorDialogShowing` 标志防重复叠加弹框（原来 `onResume` 每次都会触发
  刷新，现在改成显式「刷新」按钮 + 首次进入时刷新）。

**⚠️ `javac -cp android.jar` 验证不到「JDK 有、android.jar 没有」的方法**
JDK 21 的 `--release` / `-source 21` 会让 `java.*` 从 **JDK 的 platform module** 解析，android.jar
只当普通 classpath；而 AGP 把 android.jar 当 bootclasspath。结果是 `getClassLoadingLock` 这类 libcore
私有方法在本地编译通过、AGP 下 `找不到符号`。`-bootclasspath` / `-Xbootclasspath/p` 又与 `--release 21`
互斥（只允许 `-source 8`，但 8 不支持 lambda）。**校验办法**：把 android.jar 里的 `java/**/*.class`
解出来，`javap -p <解出的文件>`（**不能** `javap -cp android.jar java.lang.X`，它同样优先走 JDK），
再和源码里对该类成员的调用比对。写涉及 `ClassLoader` / `PackageManager` / `Bundle` 等系统类的子类或
反射代码时必须过这一步。

---

## 4. native 侧（`Bcore/box-native/src/main/jni/`）

CMake 里源文件是**显式列举**的，共 **10 组** `BOX_*_SOURCES`：`BOX_CONFIG_SOURCES` / `BOX_HOOK_SOURCES` /
`BOX_COMMON_SOURCES` / `BOX_IO_SOURCES` / `BOX_EXEC_SOURCES` / `BOX_HIDE_SOURCES` /
`BOX_SYSCALL_SOURCES` / `BOX_CRC_SOURCES` / `BOX_LINK_SOURCES` / `BOX_PRELOAD_SOURCES`。
**新增 .c 必须同步改 CMake，否则链接期 undefined。**

另有 **vendored 第三方库 `Bcore/box-native/xDL/`**（MIT，2.4.0），编成 STATIC `box_xdl` 后链进
`vmpreload` + `vmcore`。详见 §4.0a。

产物：
- `libvmpreload.so` = config + hook + common + io + exec + hide + syscall + crc + link + preload 全量
  （LD_PRELOAD 进访客原生进程）。
- `libvmcore.so` = 只有 `vmcore.c`（JNI 入口，**4 个 native**）+ `lsplant/` **3 个 cpp**（`lsplant-bridge` / `lsplant-helper` / `lsplant-unhook-guard`）；
  通过 `DT_NEEDED` 依赖 vmpreload。

**目录形态（C 化后，改动前必读）**：**每个子目录只有一个 `<模块>.h`**，对外全是 `box_<模块>_*` 自由函数
（没有 namespace / class / static 成员）：`config/config.h`(`box_config_*`)、`hook/hook.h`+`hook/backends.h`
(`box_hook_*`)、`common/util.h`+`common/syscall_util.h`+`common/containers.h`(`box_util_*` / `sys_*` /
`box_buf_t` 等容器)、`io/io.h`(`box_io_*`)、`exec/exec.h`(`box_exec_*`)、`hide/hide.h`(`box_hide_*`)、
`syscall/syscall.h`(`box_syscall_*`)、`crc/crc.h`(`box_crc_*`)、`link/link.h`(`box_link_*`)、
`preload.h`(`box_preload_*`)、`lsplant/lsplant-bridge.h`+`lsplant/lsplant-helper.h`+
`lsplant/lsplant-unhook-guard.h`(`box_lsplant_*`)；宿主侧 `link_service.h`(`box_link_service_*`) /
`link_ancestry.h`(`box_link_ancestry_*`)。命名规则见 §4.7a 与 `C_STYLE.md`。
根目录另有 `preload.c`、`preload.h`、`vmcore.c`、`vm_vpid.h`、`log.h`（guard = `BOX_LOG_H`）、
`prefix.h`、`prefix_vmcore.h`、`CMakeLists.txt`。**`vmcore.hpp` 已删除。**

### 4.0a xDL（`Bcore/box-native/xDL` + `common/xdl-bridge.c`）

`dlopen` / `dlsym` / `dl_iterate_phdr` 的增强实现，**仓库内 vendored 上游 2.4.0，未修改**。
完整文档 `docs/struct/30-native/09-xdl.md`。

**硬规则：任何模块都不直接调 `dlopen` / `dlsym` / `dl_iterate_phdr`，也不直接调 `xdl_*`，
一律走 `common/xdl-bridge.h` 的 `box_xdl_*`。**

两条真机踩出来的限制：
1. **linker 命名空间**：Android 7 起 APEX / 系统私有路径下的库不在应用命名空间里，
   `dlopen` 按名字和绝对路径都被拒（`W linker: ... is not accessible for the namespace:
   [name="clns-10", ...]`）。插件自己的 so 更极端：`System.load(绝对路径)` 会建**独立
   命名空间**，连宿主 `libvmcore.so` 都不在里面 → 插件要用 xDL 必须把 xDL **编进自己
   的 so**（`plugins/plugin-xposed/src/main/cpp/CMakeLists.txt`，路径
   `../../../../../Bcore/box-native/xDL`，与 plugin-kirito 编 Dobby 同款深度）。
2. **hidden 符号不在 `.dynsym`**：ART 用 hidden visibility，C++ 内部符号只在 `.symtab`
   / `.gnu_debugdata`。而 `.symtab` **只在磁盘文件里**（`e_shoff` 指向文件尾部，那些页
   不属于任何 `PT_LOAD`，进程内存无映射，按内存读 SIGSEGV）→ 必须按需 mmap 文件。

桥接层 API：`box_xdl_open/close`、`box_xdl_sym`（**先 `.dynsym` 后 `.symtab`**，顺序固定，
反过来每次查询都要读盘/解 xz）、`box_xdl_sym_export` / `box_xdl_sym_hidden`、
`box_xdl_lookup*`（一次 open+sym+close，低频用）、`box_xdl_address_info`、`box_xdl_iterate`、
`box_xdl_is_loaded`。

**`xdl_addr` 的 `cache` 参数不能传 NULL**（`xdl.c` 里 `*(xdl_t **)cache = handle` 会解引用），
`box_xdl_address_info` 用函数级 `static void *cache` 满足它。
**`xdl_close` 返回的是内部 linker handle**（`FORCE_LOAD` 时非 NULL），不是 NULL，原样透传。
**`xdl_lzma.c` 运行期从 `/system/lib64/liblzma.so` 取符号**，不是编译期依赖 →
不需要 `find_package(xz)`，插件也不需要 xz prefab。

**桥接层的第二批入口（`0.9.33`）**：初始化阶段会成百次地问同一批符号，`open/close` 式
入口不适合，按意图分三条 ——

| 想找什么 | 用哪个 | 关键事实 |
|---|---|---|
| 系统库导出符号（`dlopen`/`android_dlopen_ext`/`mprotect`/`dl_iterate_phdr`/`__system_property_*`） | `box_xdl_system_sym` | **API 24 之前这些由 `libdl.so` 导出，之后才并进 `libc.so`**（NDK stub 已验证：api23 的 libc.so 里一个都没有）。所以必须按 libc → libdl 两个都试，否则 API 23 设备上加载监听整体失效 |
| linker 私有符号（`__loader_dl_iterate_phdr`/`__loader_dlopen`/`__dl__ZL10g_dl_mutex`） | `box_xdl_linker_sym` | 只在 `ld-android.so`/`linker64`/`linker` 里；libc 里那条只是**4 字节 `b` 跳板**，装不下 Dobby 的 12/16 字节补丁 —— 这正是 `phdr_hider` 保底路径存在的原因 |
| 任意库普通符号（安装器按 library 名查） | `box_xdl_system_handle` + `box_xdl_sym_export` | 句柄按 5 个槽位（libc/libdl/linker64/linker/ld-android）缓存，失败也缓存 |

外加：`box_xdl_is_system_library`（安装器的系统集合回退判据）、`box_xdl_probe_loadable`
（`XDL_TRY_FORCE_LOAD` 探测，仅诊断）、`box_xdl_library_info`（句柄 → 路径/load bias/phdr）、
`box_xdl_main_executable`（主可执行映像）。

**三个必须记住的语义差异（踩过就会崩）**：

1. **`xdl_iterate_phdr` 会跳过主可执行映像**。`xdl_iterate_by_linker_cb` 里
   `'\0' == info->dlpi_name[0]` 直接 `return 0`，而 bionic 给 main executable 的
   `l_name` 就是空串 → 想拿主程序那一行必须用 `box_xdl_main_executable`。
2. **`xdl_iterate_phdr` 默认只给 basename**。`crc/crc_image.c::collect_module` 按
   `dlpi_name[0] == '/'` 判磁盘模块、`syscall_scan.c::find_library_match` 第一判据是
   完整路径相等 —— 这两处**必须传 `XDL_FULL_PATHNAME`**，否则系统库全被当成「没有磁盘
   文件」，crc 的索引直接是空的。开了之后 xDL 只对**非绝对路径**的条目去 maps 补路径。
3. **xDL 的 `dli_fbase` 是 load bias，不是 ELF 头地址**。bionic `dladdr` 的 `dli_fbase`
   是 `soinfo::base`（首个 PT_LOAD 的 `p_vaddr` 非 0 时两者不同）。按 `dli_fbase + e_phoff`
   去读程序头在 `p_vaddr != 0` 的 so 上是错的 —— 要 phdr 就用 `box_xdl_library_info`。

**`xdl_addr` 的缓存链表无锁，必须自己串行化**。`xdl.c` 里 `handle->next = *cache;
*cache = handle;` 是两个线程同时写表头就坏。所以 `box_xdl_address_info` 内部有一把
**静态初始化**的互斥锁（`PTHREAD_MUTEX_INITIALIZER`，**不是** `pthread_once`：本库会被
LD_PRELOAD 进会 fork 的访客进程，fork 落在 `pthread_once` 的 in-progress 窗口里时子进程
会永久卡住 —— 与 `preload.c` 里「幂等不用 pthread_once」是同一条约束）。
它也**不可重入**：不能在 hook 掉 `dl_iterate_phdr` 之后、再从那条回调路径里调它。

**`hide/phdr_hider.c` 的「回调是否属于框架」判据从 `dladdr` 换成了地址区间**：安装时用
一次 `box_xdl_address_info` 拿到自己的 `dli_fbase` + `dlpi_phdr`/`dlpi_phnum`，按 PT_LOAD
算出 `[g_own_low, g_own_high)` 存下来；每次枚举回调只做一次整数比较。这同时消灭了上面
那条重入 —— `xdl_addr` 内部那次枚举的回调指针也落在本库区间里，一样被判成「框架自己的」，
于是直接透传、不再进反查。（注意用的是 xDL 的 `dli_fbase` = load bias，与 bionic `dladdr`
的 `dli_fbase` = `soinfo::base` 不是一回事，见上面第 3 条。）

### 4.1 preload 框架（`preload.c`）

- `register_builtin_modules()`（`preload.c:73`）注册 **4 个模块**，**priority 决定顺序**：
  `link`=`BOX_PRELOAD_PRIORITY_LINK`=0、`hide`=100、`io`=200、`syscall`=300（四行在 `:74-78`）。
  它是**普通函数，没有 `std::call_once`** —— 幂等靠 `g_has_run`（`preload.c:32`）在注册表锁内检查并置位
  （`:111` 检查、`:116` 置位）。
  `link` 排最前是因为 hide / io / syscall 都必须在拿到 clientconfig（目录前缀、隐藏名单）之后才能
  正确初始化；link 下发隐藏名单时只往 hide 的原子槽里写函数指针，hide 无论何时装 read hook 都认这份。
- **`crc`=400 那行在源码里彻底不存在**（不是注释，是连注释都没有）：crc 代码仍编译进 `libvmpreload.so`
  （`BOX_CRC_SOURCES` 7 个 .c 一个没少），但**不初始化**。要启用得**新增**
  `box_preload_register_module("crc", &box_crc_preload_init, BOX_PRELOAD_PRIORITY_CRC);`；
  调试「crc 是否是崩溃主因」也用这一行做二分。
- `box_preload_run()`（`preload.c:104`）：`g_has_run` 保护 → `sort_by_priority()`（`preload.c:82`，
  **手写插入排序**，不是 `std::stable_sort`）→ `box_hook_log_config()` + `box_hook_prepare()`（失败只
  `LOGW("preload: PLT hook backend unavailable; inline backend (%s) only")`）→ 逐个调用。
  **没有 `vm_preload_fini()`**（已删除，别找）。
- 入口 `vm_preload_init()` 是 `__attribute__((constructor))`，**只由 `BOX_VPID`（唯一引导变量）门控**
  （`box_preload_is_enabled()`（`:105`）只读这一个变量，`strtol >= 0` 即启用）。读 `BOX_*` 的 `getenv`
  只剩两处：`preload.c:106` 与 `link/link_client.c:418`，读的都是同一个 `BOX_PRELOAD_VPID_ENV_NAME`。
  **`is_enabled()` 是 env 门，不是能力开关** —— 不要把它和已删除的那些运行期 boolean 开关混为一谈。
- **preload 构造函数早于同 DSO 的 C++ 静态构造器**：non-Java exec 子进程里 `vm_preload_init` 是 `.init_array` 中段的一项，而 lsplt.cc 的 `_GLOBAL__sub_I_lsplt.cc` 在它之后 → hide 的 map hider 一装 PLT hook 就进 `lsplt::RegisterHook`，`register_info`（std::list）还是零值，`emplace_back` 写 sentinel 的 `+8` 直接 SIGSEGV（`fault addr 0x8`）。规则：preload 调用的代码不得依赖命名空间作用域的动态初始化 C++ 对象，`lsplt.cc` 的 mutex/list/map 已改函数内静态，页大小改按需 `getpagesize()`；实测栈（`libvmpreload.so`: `box_hide_install_map_hider` → `box_hook_installer_install` → `box_lsplt_bridge_register_hook` → `RegisterHook` → `list::__link_nodes_at_back`）。
- ⚠️ 代码注释里关于「终止接收者 quit 必须无条件安装」「fatal 模块」的描述是**历史遗留**，
  与实际不符（`fatal/` 目录和 quit 已在 `0.7.66` / `0.7.80-W` 删除）。
- registry / mutex 放在堆上且**永不析构**：本库被 LD_PRELOAD 进访客进程后，`__cxa_finalize` 在 fork
  出的父子进程里各跑一遍会触发 bionic FORTIFY `pthread_mutex_destroy called on a destroyed mutex`
  → 访客退出码 134。

### 4.2 `hook/` 机制层（与业务无关的 hook 基础设施）

| 文件 | 内容 |
|---|---|
| `hook/hook.h` | **唯一的公共头**，全部 `box_hook_*` 自由函数：`enum InlineFramework` / `PltFramework`、宏 `BOX_HOOK_INLINE_FRAMEWORK` / `BOX_HOOK_PLT_FRAMEWORK` / `BOX_HOOK_PLT_SCOPE_ALL`（**编译期常量，运行期没有开关**）、`BOX_HOOK_MAX_SEEN=512`、`box_hook_uses_inline()` / `box_hook_uses_plt()` / `box_hook_inline_backend_name()` / `box_hook_plt_backend_name()`、`box_hook_slot_t`（`_Atomic(void *) fn`）、`box_hook_once_t`、`box_hook_install_t`（7 字段）、`enum box_hook_inline_outcome_t`、`box_hook_spec_t`、`box_hook_installer_t`、`box_hook_slot_get` / `box_hook_slot_get2` / `box_hook_slot_publish` / `box_hook_slot_available` / `box_hook_publish_to_slot` / `box_hook_make_spec` / `box_hook_prepare()` / `box_hook_log_config()` / `box_hook_install()` |
| `hook/backends.h` | 四个后端的薄封装声明（`namespace box` 内**自由函数**，不是公共接口）：`dobby_patch_size` / `dobby_has_room` / `dobby_install`、`shadowhook_prepare` / `shadowhook_install`、`bytehook_prepare` / `bytehook_install`、`lsplt_prepare` / `lsplt_install` |
| `hook/hook_backend.c` | **后端分发器**：`box_hook_install(Install)` 按 `force_inline` / 常量决定走哪条腿；**PLT 优先、inline 兜底**。内部：`entry_slot()` 哈希（1024 槽、`>>40 & 1023`）、`patch_inline_entry` / `patch_inline_once` / `install_inline_leg` / `install_plt_leg`、`box_hook_slot_publish` / `slot_available` / `publish_to_slot` |
| `hook/dobby_backend.c` | inline 后端 A：`dobby_patch_size` / `dobby_has_room` / `dobby_install`（补丁空间检查、无 trampoline 回滚） |
| `hook/shadowhook_backend.c` | inline 后端 B：`box_hook_shadowhook_prepare`（`shadowhook_init(MULTI)`，`pthread_once`）/ `shadowhook_install`（`shadowhook_hook_func_addr_2` + `SHADOWHOOK_HOOK_WITH_MULTI_MODE`；errno 分类：island 耗尽 40/41/42、DUP 20/36、MODE_CONFLICT 43） |
| `hook/bytehook_backend.c` | PLT/GOT 后端 A：`shadowhook_prepare()` + `bytehook_init(MANUAL)` + `bytehook_hook_partial(all)` 长期任务；新 so 靠 ShadowHook 的 dl-init 监视自动补 |
| `hook/lsplt_backend.c` | PLT/GOT 后端 B：`lsplt::RegisterHook(dev, inode, symbol, replacement, nullptr)` + `CommitHook()`。按 (dev,inode) 定位、没有 dl-init 监视（靠 `box_syscall_register_library_load_observer()` 重新提交）、忽略 `callee` 与 `backup` |
| `hook/libc_hook.c` | `box_hook_installer_t` 的实现：**`box_xdl_system_handle` 拿缓存句柄 + `box_xdl_sym_export` 查符号**（不再 `dlopen`/`dlsym`，见 §4.0a）、查不到时对系统库走 `box_xdl_system_sym` 回退（API 24 之前的 libdl 导出）、函数过短放弃、无 trampoline 回滚。纯 inline 配置下**同地址去重**（arm64 上 `stat64`/`creat64`/`scandir64` 常与基础符号同地址，重复补丁会失败）；有 PLT 腿时原样放行（别名对应不同 GOT 槽，必须逐个装）。业务侧只写 `box_hook_spec_t` 表 |
| `hook/README.md` | 后端选型与踩坑笔记 |

> 旧文件 `hook/hook_slot.h` / `hook/hook_once.h` / `hook/hook_config.h` / `hook/hook_backend.h` /
> `hook/self_libraries.h` / `hook/libc/libc_hook.{h,cpp}` 与 `hook/{dobby,shadowhook,bytehook,lsplt,libc}/`
> 子目录**全部删除**（本次重构），内容已合并进上面两个头 + 六个平铺 `.c`，外加一个 `hook/lsplt_bridge.cpp`（lsplt.hpp 是 C++）。
> 「自身库名单」不再有独立包装：判定统一走 `box_config_is_self_library()`（`config/config.h`）。

#### 4.2.1 hook 后端：两个互相独立的槽位

**没有构建参数，也没有运行期开关**。Dobby / ByteHook / ShadowHook / LSPlt 无条件编译链接进 `libvmpreload.so`，
谁真的下 hook 由 **`hook/hook.h` 里的 `#define` 宏**决定（**当前值**：
`#define BOX_HOOK_INLINE_FRAMEWORK BOX_HOOK_INLINE_DOBBY`（`hook/hook.h:41`）、
`#define BOX_HOOK_PLT_FRAMEWORK BOX_HOOK_PLT_BYTEHOOK`（`:42`）、`BOX_HOOK_PLT_SCOPE_ALL`（`:44`，默认 1）。
旧 `hook/hook_config.h` 已删除 —— 常量搬进 `hook/hook.h` 的宏，运行期无法修改。
改宏等于改编译期策略：`box_hook_uses_inline()` / `box_hook_uses_plt()` / `box_hook_inline_backend_name()`
/ `box_hook_plt_backend_name()` 会跟着折叠成常量。

⚠️ **这三个值改过六次，读任何旧笔记前先看 `hook/hook.h` 本身**：`f87b56b`(0.8.7) 初始 `NONE`+`BYTEHOOK`；
`9afba2c`(0.8.8) → `DOBBY`+`NONE`；`23e2ec5`(0.8.9) → `SHADOWHOOK`+`BYTEHOOK`；`6f692e0`(0.8.10) →
`NONE`+`BYTEHOOK`；`5bc17dc`(0.8.13) → `DOBBY`+`BYTEHOOK`；`dfa8b50`(0.8.15) 又把 PLT 试成 `NONE`；
`6c05ef9`(0.8.20) 起 → **`BOX_HOOK_INLINE_DOBBY`+`BOX_HOOK_PLT_BYTEHOOK`（HEAD）**。
**但有效行为仍是「PLT 优先、inline 兜底」**（`box_hook_uses_plt()` / `box_hook_uses_inline()` 与 `hook/hook_backend.c` 的 `install_plt_leg()` 顺序共同决定）：两条腿都配好时 inline
只用于 ① `force_inline` 点 ② PLT 腿不可用（`bytehook_prepare` 失败 / 模式冲突 / 任务登记失败 → 整表
回退）。普通符号**不会**走 inline。

- **inline 是必配项**：`box_hook_InlineFramework::kNone` 只作为「`hook/hook.h` 常量被改错」的哨兵 ——
  `log_backend_config()` 打一条 LOGE，`install()` 直接返回未安装。没有「纯 PLT 配置下 force_inline
  退回 Dobby」这条隐式路径了（`force_inline_framework()` / `force_inline_backend_name()` 已删除）。
- **为什么 inline 是单选枚举而不是两个 bool**：Dobby 与 ShadowHook 都改写同一函数入口的头几个字节，
  同时开只会互相覆盖（后装的看到入口已是跳转指令，要么失败要么把前者 trampoline 写坏）。
- `hook/hook.h` 的 `class Hook` 只暴露 `uses_inline_hook()` / `uses_plt_hook()` / `inline_backend_name()` /
  `plt_backend_name()`，业务层只读这几个函数（`uses_both_legs()` / `plt_scope_all()` /
  `backend_name()` 已删除）。

**安装判定（`hook_backend.c` 的 `install()`，三层扁平、无嵌套）**
① 参数校验 → ② `kInlineFramework == kNone` 直接返回未安装 → ③ `force_inline` 走 `install_inline_leg()`
→ ④ 配了 PLT 且 `install_plt_leg()` 返回 true 就返回 → ⑤ 否则 `install_inline_leg()` 兜底。
`box_hook_install()` 返回 `box_hook_inline_outcome_t`（`BOX_HOOK_INLINE_FAILED`/`_INSTALLED`/`_ALREADY_HOOKED`/`kHookedByOther`，后两者都不算成功）。
**代价**：libc 内部直接调用（`readdir`→`getdents64`、`system`/`popen`→`execve`）与 dlsym 函数指针
不再被自动覆盖，必须由调用方标 `force_inline`。
两条腿**不会**在同一次安装里都落地；将来若要改，顺序上必须 **inline 先行、且 PLT 不得发布 dlsym 入口**：
`box_hook_slot_publish` 只认第一次，先发布入口地址会让 inline 的 trampoline 永远写不进槽 → 自递归。

**`force_inline` 的使用点（PLT 腿覆盖不到）**：`syscall/mprotect.c:141`（`box_hook_install()` 调用，授可执行权限
的调用可能来自任何 ELF）、`hide/phdr_hider.c`（`box_hook_installer_hook("dl_iterate_phdr", ..., /*force_inline=*/true)`）
与同文件后面的 `box_hook_install_request()`（`symbol = "__loader_dl_iterate_phdr"`，`callee = "ld-android.so"`，
符号在 linker 里不在 libc 里，用 `box_xdl_linker_sym` 取）。
落地成功时**不能**把 dlsym 地址当原始实现发布（入口已被改成跳替换实现 → 无限递归）。

⚠️ **`io/io_install.c` 里现在一条 `force_inline` 都没有**：`const box_hook_spec_t g_path_hooks[]`（`:11`，100 条 `box_hook_make_spec`）里 `getdents64` 与 `execve` 都是
`false`（`6f692e0` 改的；`hook/hook.h` 的 `struct Install` 注释里的旧例子已过期）。后果：`readdir` → `getdents64` 与 `system`/`popen` → `execve` 的 libc 内部
直接调用**不再被自动覆盖**，只有访客 so 走 GOT 的调用会被拦。原因是纯 PLT 配置下走 inline 会把 libc
代码页改成 rwxp（§5.7A），代价与收益不对称。恢复时改回 `true`，但要同时确认
`restore_code_pages_strict()` 生效。

**数量上限与降级**
- **island 池上限**：ShadowHook 在 arm64 只在入口写一条 4 字节相对跳转，二级绝对跳转放 island 池。
  池按 ELF 分配，4KB 页约 256 点、16KB 页约 1024 点；耗尽时安装失败并返回 errno 40/41/42
  （`HOOK_ISLAND_{EXIT,ENTER,REWRITE}`）→ 调用方应降级到 PLT 腿或放弃该点。它是库的容量上限、
  不是配置错误。好处是**短函数也能打**（不受 Dobby 的 12/16 字节 `has_room_for_patch` 限制）。
- **`g_entries`：入口状态，由分发器自己记**。定长开地址哈希：
  `kEntryCapacity = 1024`（必须 2 的幂）、`kEntryProbeLimit = 64`、
  `std::atomic<uintptr_t> g_entries[1024]`（0 = 空槽，从不删除），
  哈希 `value = (uintptr_t)target >> 2; value ^= value >> 17; value *= 0x9e3779b97f4a7c15ULL;
  index = (value >> 40) & 1023`。入口至少 4 字节对齐，低 2 位存标记：
  `ENTRY_MARK_OURS` = 本项目补丁已落到该入口，`ENTRY_MARK_FOREIGN` = 入口已不是原始字节但不是我们改的
  （另有 `ENTRY_MARK_NONE`）。`lookup_entry()` 线性探测遇空槽即判定不存在；`record_entry()` 用 CAS 抢槽且
  `ENTRY_MARK_OURS` 不被 `ENTRY_MARK_FOREIGN` 覆盖。`patch_inline_once()` 命中 `ENTRY_MARK_OURS` →
  `BOX_HOOK_INLINE_ALREADY_HOOKED`，命中 `ENTRY_MARK_FOREIGN` →
  `BOX_HOOK_INLINE_HOOKED_BY_OTHER`（不再重写别人的 trampoline）。
  理由：「这个入口补过没有」**不能**从配置推断 —— 纯 PLT 配置下 `force_inline` 点仍会用 Dobby 真补几个
  地址；反过来 `box_hook_installer_resolve()`（`hook/libc_hook.c:36`）的「同地址别名」只是「别重复打补丁」的提示。两者混淆的后果：
  把补过的判成没补 → 再补一次（DUP/代理链）；把没补的判成补过 → 把 dlsym 入口当原始实现发布 →
  转发跳回自己 → 无限递归。
- **为什么从「64 槽定长数组」改成哈希（0.8.10 事故）**：旧版 64 槽 + `g_inline_patch_reserved` 计数器，
  注释断言「force_inline 点个位数，64 足够」。实际 `kShadowhook`+`kBytehook` 时仅 `io_install.c`
  一张表就 ~100 个符号，必然溢出；而「记不住」的真实后果不是「重复补一次」，而是 PLT 腿发布入口地址
  → `hooked_pread` 从 `g_pread` 拿到自己 → 512 帧后 sp 撞 guard page（SEGV_ACCERR）。
  现在的降级：探测链用尽时 `g_entry_record_complete.store(false)`（单调不可逆），
  此后 `target_may_be_rewritten()` 恒为 true（不发布原始实现，转发退回裸 syscall）。
  **不要再加回「记满就静默 return」**——那正是那次崩溃的成因。
- **`box_hook_install_t` 的 `inline_already_installed` 字段已删除**：它只能表达「这是别名」，表达不了「上次真的补成功了」，
  据此跳过会让失败过的补丁永不重试。现在 `patch_inline_once()`（`hook/hook_backend.c:114`）只在
  `entry_slot() == kMarkOurs` 时跳过；`box_hook_installer_resolve()` 的结果只剩地址一个字段。

**`box_hook_inline_outcome_t`：把「装没装上」和「入口是不是原始字节」分开**（`box_hook_inline_outcome_t`，`hook/hook.h:38`）
`kFailed`（入口仍是原始字节）/ `kInstalled`（本次补上、已发布原始实现）/ `kAlreadyHooked`（入口已是
改写状态、链上是我们自己）/ `BOX_HOOK_INLINE_HOOKED_BY_OTHER`（入口已改写但不是我们改的）。
`kHookedByOther` **不算成功**：替换实现根本不会被执行（`install_inline_leg()` 只认前两者）。
**不要退回成 `bool`**：旧接口把「库报错」与「同一入口已装过、这次没拿到转发目标」混成同一个 `false`，
`install()` 于是认为入口未改写、转头让 PLT 腿 `publish(dlsym 入口)` → 转发即跳回自己 → 无限递归
（0.8.10 冷启动 SIGSEGV 的实测成因）。各后端归约：
ShadowHook 的 `HOOK_DUP`/`DUP`/`HOOK_MULTI_DUP`/`MODE_CONFLICT` 与「`orig_addr == target`（入口被原样
回填）」一律 → `kHookedByOther`（DUP 只说明入口已有代理，无法证明那层就是我们，所以不能让
`force_inline` 点据此跳过保底路径；真属于我们自己的重复安装由分发器的补丁记录判为 `kAlreadyHooked`）；
Dobby 的 `original == request.target` → `DobbyDestroy` + `kHookedByOther`；`bytehook_install()` 兜底
拒绝 `target == replacement` 的发布。

**为什么不做成构建参数**：四个库都无条件编译链接，`hook/hook.h` 的 `BOX_HOOK_*_FRAMEWORK` 宏只决定哪条腿真下 hook；
`exec/exec_shim.c` 的解包清单同理不参数化（来自宿主下发的 `Config` shim 表）。参数化后 Gradle 属性与
CMake 缓存一旦不同步就是「链接了却没解包」/「解包了却没链接」，只在访客进程炸（`exit 127`），
排查成本远高于收益。

**第三方式库依赖与打包**
- `com.bytedance:bytehook:1.1.2` + `com.bytedance.android:shadowhook:2.0.1` + `org.lsposed.lsplt:lsplt:2.1`（AAR prefab，目标名
  `bytehook::bytehook` / `shadowhook::shadowhook` / `lsplt::lsplt`），`Bcore/box-native/build.gradle` 无条件声明。
  CMake 里三个 `find_package` 都要显式写 —— 三个 AAR 的 `prefab.json` 的 `dependencies` 都是空数组，
  `find_package(bytehook)` 不会带出 shadowhook。**不能** `add_subdirectory` 编源码：bytehook/shadowhook 的
  CMakeLists 都要求 `cmake_minimum_required(VERSION 4.0.2)`（本项目 3.22.1）且用 `-Weverything -Werror`；
  LSPlt 的 CMakeLists 在 `LSPLT_STANDALONE=ON` 时要 `find_package(cxx)`，而本项目已 exclude
  `dev.rikka.ndk.thirdparty:cxx`，只能用它的 prefab。
- LSPlt 的 AAR **只带 `prefab/`、没有 `jni/`**（对比 bytehook/shadowhook 两处都有），所以 pickFirsts
  不需要第三条；它的 `prefab.json` 也没有 dependencies（不像 bytehook 会牵出 shadowhook）。
- **必须保留的 `pickFirsts`**：两个 AAR 把同一个 ELF 装了两份 —— `jni/<abi>/lib{bytehook,shadowhook}.so`
  （strip 过）与 `prefab/modules/<mod>/libs/android.<abi>/*.so`（带 debug_info、未 strip），BuildID 相同。
  box-native 开 `prefab = true` 且 `vmpreload` 通过 prefab 目标链接，AGP 的 `copyDebugJniLibsProjectOnly`
  会把 prefab 那份复制进 `library_jni`，宿主合并时与 AAR 自带 `jni/` 撞成
  `2 files found with path 'lib/arm64-v8a/lib….so'`。因此 `app/build.gradle` 的
  `packagingOptions.jniLibs` 必须同时 pickFirst `**/libbytehook.so` 与 `**/libshadowhook.so`
  （用 `.add()`，AGP 9 的 `pickFirsts` 是只读 Set 属性无 setter）。**不要**改用
  `packaging { excludes }` 删 `jni/` 那一份：prefab 副本在 `library_jni` 里、由 CMake 运行时依赖决定
  是否入包，exclude 掉 AAR 的 `jni/` 在未开 prefab 的变体里会把 so 彻底弄丢。
- ShadowHook AAR 额外带 `libshadowhook_nothing.so`（1112 字节空壳，prefab 里没有对应项，不冲突）。
  **这个空壳不能删**：libshadowhook 在 `sh_linker_init()` 末尾按名 `dlopen` 它来触发 linker 的 soinfo
  布局扫描，拿不到就 `init-errno 12` 整条初始化失败、PLT 腿全灭（§5.7H）。
- **新增任何注入库时只改一处**：`Bcore/src/main/java/xin/micro/blackbox/server/link/LinkEncapsulation.java`
  的四份名单 —— `HIDDEN_LIBRARIES`（短名）/ `SELF_LIBRARIES`（so 全名）/ `SHIM_LIBRARIES`（so 全名，
  exec 解包到 `/files/.shim/`）/ `OWNED_DIRECTORIES`（目录子串）。它们在子进程注册时随回包下发，
  native 侧统一落在 `config/config.h` 的 `box_config_*`（§4.7）。`libbytehook.so` 的 `DT_NEEDED` 含
  `libshadowhook.so`，两个必须落在同一目录，否则访客 `LD_PRELOAD` 解析依赖失败 → `exit 127`。

**为什么 MANUAL 而不是 AUTOMATIC（ByteHook）**：AUTOMATIC 下 GOT 里写的是 hub trampoline，每个替换函数
必须 `BYTEHOOK_STACK_SCOPE()` + `BYTEHOOK_CALL_PREV` 走它自己的 per-thread 帧栈（上限 16 帧），
与「从 `box_hook_slot_t` 取原始地址转发」的模型不兼容，帧栈满就 abort。MANUAL 下 GOT 直接写 `new_func`，
`get_prev_func`/`pop_stack` 会 abort，原始实现只能从 hooked 回调（`status_code == ORIG_ADDR`）拿 ——
本实现改用**调用方 dlsym 的结果**，更可靠（GOT 旧值取决于链接器解析顺序，还可能被别的框架先改过）。

**为什么 ShadowHook inline 固定 MULTI 模式**：SHARED（默认）要求每个替换函数返回前执行
`SHADOWHOOK_POP_STACK()`/`SHADOWHOOK_STACK_SCOPE()` 清理 per-thread 帧栈；本项目的 `hooked_*` 统一通过
`box_hook_slot_get()` / `box_hook_slot_get2()` 取原始地址转发（`io/hook_call.h` 的 `pick_original`/`dispatch` 已随该头一起删除），不调这些宏 —— 漏调的后果是
**替换实现只生效一次**，之后 hub 判定重入并直接走真实函数，**静默失效**，比直接报错更难查。
MULTI 不要求清栈、能与其它框架共存，代价是不再自动防循环递归（本项目本来就用 `box_hook_Slot` 转发，
不依赖它的重入保护）。UNIQUE 不用：同一地址只能 hook 一次、不能与 shared/multi 共存，在「别人也可能
hook」的宿主进程里太容易 `MODE_CONFLICT`。
- **`shadowhook_init` 只认第一次**：同进程重复调用直接返回第一次的结果。所以 ByteHook 后端（需要
  ShadowHook 的 dl-init 监视）与 shadowhook inline 后端共用 `box_hook_shadowhook_prepare()`（`hook/backends.h`）的同一个
  `call_once`。安装时**显式**带 `SHADOWHOOK_HOOK_WITH_MULTI_MODE`，即使有人先把默认模式 init 成 SHARED，
  我们仍走 MULTI。安装成功后 `orig_addr` 为空说明代理链没建立（转发会打到替换实现自己身上 → 无限递归），
  此时立刻 `shadowhook_unhook(stub)` 回滚并返回失败。

**已知行为**：`bytehook_add_ignore` 只有返回 0 才算成功（非 0 都是 IGNORE=25）；传 basename 即可，
64 位上 `bh_linker_elf_is_match` 对不含 `/` 的名字用 `ends_with`，同一份库解包到不同目录会被一起忽略。
`bh_task_check_pre_hook` 在「callee 名字解析不到导出地址」时会把整个 task 丢掉（一个 GOT 都不改），
所以后端在「有候选调用者但 0 修改」时会去掉 callee 限定重试一次。

### 4.3 `io/` 路径重定向（1 个头 `io/io.h` + 18 个 `.c` / 100 个 libc 符号）

> 本次重构后 `io/` **只有一个公共头 `io/io.h`**（`box_io_*` 自由函数）：旧的 `io_types.h` /
> `io_state.h` / `redirect.h` / `redirect_map.h` / `path_util.h` / `open_filter.h` / `view_filter.h` /
> `io_hooks.h` / `io_hook.h` / `hook_call.h` / `path_trace.{h,cpp}` **全部并入或删除**。
> `exec_*` / `hooks_exec.c` 已拆到 `exec/`；`syscall_util.{h,cpp}` 搬到 `common/`；`io_util.h` 改名 `common/util.h`。
> **path tracing 特性整体移除**（`box_io_set_path_trace_enabled` + `trace_path_map` 一起删除，`io/` 不再有任何运行期调试开关）。

入口：`io/io.h` 的 `box_io_init_file_redirect_hooks()`（`:442`）/ `box_io_preload_init()`（`:445`）；装表在
`io/io_install.c:11` 的 `const box_hook_spec_t g_path_hooks[]`（**100 条 `box_hook_make_spec`**），
`install_all_hooks()` 在 `:227`，`prepare_exec_hook()` 调用在 `:242`，`box_io_preload_init()` 在 `:247`。

| 文件 | 责任 |
|---|---|
| `io/io.h` | **唯一公共头**，全部 `box_io_*` + `hooked_*`：~60 个函数指针 typedef、`box_io_redirect_snapshot_t`（`:246`）、`box_io_at_path_view_t`（`:262`）、5 个 filter typedef（`box_io_open_path_filter_t` `:295` / `box_io_fd_stat_filter_t` `:301` / `box_io_fd_statx_filter_t` `:302` / `box_io_path_view_filter_t` `:303` / `box_io_dirent_hide_filter_t` `:304`）、**100 个 `extern box_hook_slot_t g_io_xxx` 槽声明**、全部 `hooked_*` 声明、`BOX_IO_DIRENT_FILTER_RETRIES = 8`（`:318`）、`box_io_init_file_redirect_hooks()` / `box_io_preload_init()` |
| `io/io_install.c` | 100 项 `g_path_hooks[]`+ `install_all_hooks()`（`:227`）+ `box_io_preload_init()`（`:247`）（不读任何环境变量，配置由 link 提前写进快照）。**全文 0 处 `force_inline`** |
| `io/io_state.c` | **100 个 `box_hook_slot_t g_io_xxx` 的定义**（这是 100 个槽的唯一定义处，别的 .c 只 include 头） |
| `io/redirect.c` | 配置与快照发布（`g_path_hooks` 之外的唯一可变状态）、`thread_local PathArena`（8 槽 × PATH_MAX，**不要加**：bionic 静态 TLS 从线程栈切，见 §5.5 栈预算）、`apply_redirect` / `apply_redirect_into` / `apply_redirect_buf` / `redirect_at_path_buf` / `reverse_redirect_into` / `is_virtual_path` |
| `io/redirect_map.c` | **纯函数**：`box_io_map_guest_path`（`:161`）/ `path_is_virtual_under`（`:237`）/ `reverse_map_path`（`:245`），与 `box-share/.../PathRedirect.java` 一一对应 |
| `io/path_util.c` | `box_io_resolve_at_path_into`（`:67`，dirfd + 相对路径 → guest 绝对路径，走 `/proc/self/fd/%d`）、`take_open_mode`、`open_flags_from_fopen_mode`、`fallback_realpath`（`:146`） |
| `io/open_filter.c` | crc 用的 open 专属路径替换钩子（只被 open 家族 7 个入口调用） |
| `io/view_filter.c` | crc 用的 fd/路径身份修正（§4.6）；唯一注册者是 crc |
| `io/hooks_{open,stat,dir,link,meta,fs,perm,temp,mnt,cwd,xattr}.c` | 11 个文件，各类 libc 包装。**每个 hook 本体统一三行**：`box_hook_slot_get(g_xxx)`（别名取 `slot_get2(g_xxx, g_xxx64)`）→ `if (original != nullptr) return original(...)` → 裸 `sys_xxx` 兜底。`io/hook_call.h` 的 `pick_original` / `dispatch` 已删除，~84 处调用点各写各的 |

**已搬出 `io/` 的东西**：`exec/`（`exec_util` / `exec_shim` / `exec_env` / `hooks_exec`）、`common/syscall_util.{h,cpp}`、`common/util.h`（原 `io_util.h`）。

**arm64 符号可用性（踩过，必读）**
- `libc.map.txt` 里标 `# arm x86` 的符号在 arm64 **不导出**（`generate-version-script.py` 的
  `has_arch_tags()`：tag 里出现任一 arch 名即视为受限）。典型：`__openat`、`__open`、`__getcwd`、
  `__fstatfs64`。**别加进安装表**，只会得到一条 `dlsym ... failed` 的 LOGW。
- bionic 的 `open`/`openat`/`__open_2`/`__openat_2` 内部都落到 `__openat`（内部符号），所以只能 hook
  `__open_2` / `__openat_2`（introduced-arm64 = 21）。
- arm64 **不存在**（不要再找）：`execveat`、`name_to_handle_at`、`open_by_handle_at`、`fchmodat2`、
  `faccessat2`、`openat2`、`shm_open`、`statmount`/`open_tree`/`move_mount`、`euidaccess`。
- **不需要单独 hook**：`posix_spawn*`/`system`/`popen`（都走 execve）、`fexecve`（execve(FdPath)）、
  `tempnam`/`tmpnam`/`tmpfile`（内部走 mktemp/mkstemp/open）、`glob`/`fts_*`/`ftw`/`nftw`/`ftok`
  （内部走 opendir/stat/open）、`dlopen`（linker 用裸 open，hook 不到）。

**实现要点**
- 每个 hook 本体只有两件事：映射路径、`dispatch`。新增 hook 照抄 `hooks_fs.c` 的形状，不要重写
  `if (original)` / `else sys_*` 分支。
- `apply_redirect`（std::string 版）被 stat/access/xattr/chmod 等大量入口共用，**不能**在里面塞
  「同一路径换一份内容」的逻辑；那类需求走 `open_filter.h` 的 `set_open_path_filter`。
  三个入口实体在 `redirect.c` 的 `apply_redirect_into` / `apply_redirect_buf`，
  `PathArena` 在 `:28`、`thread_local g_path_arena` 在 `:39`。
- **`apply_redirect_into` 开头有一段「已在虚拟根里就直接返回原路径」的短路（`0.9.31-W`）**：
  PLT 腿在 `BOX_HOOK_PLT_SCOPE_ALL` 下用 `bytehook_hook_all` 把 **libc 自己 GOT 里的槽**也改了，
  `stat()` 会走 `libc stat → (PLT) hooked_stat → libc stat → (PLT) hooked_stat → …` 的多层串联，
  每一层都重复做一次映射。短路之后只有「真实路径首次翻译」那一帧真正跑映射，其余全命中。
  **不能**按「路径里含 `/virtual`」判：那会把宿主与真机上合法的同名真实目录一起短路掉，
  必须用 `box_io_path_is_virtual_under()`（严格按本配置的两个前缀做边界比较）。
  这类「libc 内部再回到我们」的嵌套同时也会吃 `PathArena` 的槽位，所以 8 槽在两层嵌套后就
  会回头覆盖外层路径 —— 已提到 16 槽。
- `hooked_realpath`（`io/hooks_perm.c`）**用 `_Thread_local` 定长缓冲，不用 `box_buf_t`**：
  realpath 在 posix_spawn/exec 链与 ART 的 dex 路径解析里反复调用，在 hook 里 malloc 会拖住
  ART 的 GC / uffd 线程（`userfaultfd: MOVE ioctl seems unsupported: Connection timed out`）。
  它必须用 `box_io_apply_redirect_into()` 写自己的缓冲，**不能用 `apply_redirect_buf()`**：
  realpath 内部逐组件调 lstat/readlink，会反复推进环形槽覆盖外层的路径。
  `hooked_chdir` 在 ENOENT 时回退到未重定向真实路径那半是**既定行为**（访客的 `/sdcard`
  这类不在虚拟树里的目录要能进），不要顺手删掉。
- 三个入口按分配语义分工：`apply_redirect_into`（调用方缓冲）/ `apply_redirect_buf`（线程局部槽，
  vfork 安全）/ `apply_redirect`（std::string，**禁止 vfork**）。`AtPath::original` 不能删 ——
  `storage` 为空时 `path()` 返回它。
- 映射规则只有两份真源：`redirect_map.c` 与 `PathRedirect.java`。**改一边必须改另一边**。
- `/data/app/~~` 下有两类路径必须按**真实**路径打开，不能进虚拟树：①`base.apk` / `split_*.apk`
  （`isRealApkName` / `is_real_apk_name`，访客的 dex 就是它们）；②`<apk目录>/oat` 整层
  （`isRealOatPath` / `is_real_oat_path`，见下一节）。两者都在 `map_guest_path` 里同一个
  `strncmp(path, "/data/app/~~", 12)` 分支上放行，判断顺序在 `belongs_to_host` 之后。
- `hooks_temp.c`：mktemp 家族模板在 libc 内部被反复重试，必须**进入 libc 前**换成真实路径；
  调用后用 `commit()` **等长**拷回调用方模板缓冲（缓冲长度未知，绝不能整串覆盖）。
- `hooks_mnt.c`：mount 的 source 与 quotactl 的 special **只在绝对路径时**才映射（"none"/tmpfs/设备名不是路径）。
- **兜底一律走裸 syscall**（`syscall_util.{h,cpp}`，~55 个 `sys_*`）：chown 家族→`sys_fchownat`、
  utime 家族→`sys_utimensat`、`statvfs` 由 `sys_statfs` 逐字段转换且要**清掉 `f_flags` 的私有
  ST_VALID=0x0020**、`scandir`→自实现 `scandir_at()`（`sys_openat`+`fdopendir`+`readdir`，目录项按
  `(d_reclen+3)&~3` 复制，不能调被 hook 的 opendir）。
  原因：这些 libc 函数正在被 inline hook，trampoline 未发布时再调同名 libc 会**重入 hook 本体**。
- 没有裸 syscall 可降级的符号（`pathconf`）在 trampoline 缺失时明确返回 `ENOSYS`，不要假装成功。
- 栈上残留：**已清零**，全部走 `thread_local`（§5.5）。

**execve（最危险的一段）**
- `hooked_execve`（`hooks_exec.c:204`）用 `g_argv_busy.exchange(true)` 抢 `ArgvScratch g_argv`，
  抢不到就原样 `sys_execve` 退回；出口 `finish()` **先 `store(false)` 再 `exec_final`**（成功的 execve
  不返回，vfork 父进程必须看到标志已清）。
- `ArgvScratch`（`final_argv`/`source`/`mapped_program`/`mapped_interpreter`）与 `EnvScratch`
  （`exec_env.c`，约 60KB）**全部放 `.bss`**。不要再往栈上加 `PATH_MAX` 数组。
- 三件内核/链接器提前消费、必须在这里处理的事：shebang 解释器路径、ELF `DT_RUNPATH`→`LD_LIBRARY_PATH`、
  SELinux（用 `linker64 PROGRAM ARGS` 代跑，`kSystemLinkerPath = "/system/bin/linker64"`）。
- 下发环境变量：**只剩一个 `BOX_VPID=<n>`**（值取自 `RedirectSnapshot.vpid`，即父进程的 vpid；链接注入
  机制 `LD_LIBRARY_PATH`/`LD_PRELOAD` 仍在），`kInjectedEnvEntries = 4`。调用方 envp 里旧的 `BOX_VPID`
  会被丢弃（bionic `getenv` 取第一个匹配项，不丢旧值会盖住新值）。`build_exec_env` 返回 nullptr 表示
  溢出/不可用，调用方沿用原 envp 并记一条 `env-overflow` 轨迹。
- 失败轨迹：`<internal_prefix>/exec_trace.log`，限 200 行（`kTraceLineLimit`），只用 `write(2)`。

### 4.3.1 访客的 AOT / vdex 复用（`/data/app/~~*/oat`）

> ⚠️ **2026-12-16 已回退：`PathRedirect.isRealOatPath` / `redirect_map.c::is_real_oat_path` 已删除，
> `/data/app/~~*/oat` 重新按虚拟路径映射（ENOENT），ART 退回读 APK 内 dex。** 原因：
> 放行后 ART 会加载 `base.vdex`（`OatFileBackedByVdex`），`DexFile.mInternalCookie[0]` 变成
> 非 0 的 `OatFile*`；访客若按「cookie[0] 是 DexFile*」遍历（`com.calvin.sigcheck` 的
> `checkMemDex` 就是这样，Android 11+ 的 cookie[0] 其实是 `OatFile*`、DexFile 从下标 1 开始），
> 会去读 `OatFile+8`（`OatFile::location_` 是 `std::string`，其首 8 字节是 libc++ 长串的
> `cap/is_long` 位域；101 字节的 `base.vdex` 路径对应 0x69）再按 `DexHeader*` 读
> `checksum`（偏移 8）→ SIGSEGV fault addr 0x71。`is_real_apk_name`（base.apk）的放行保留。
> 下面是当时启用该特性时的分析，仅作历史记录/如果要重新启用时的背景。

**背景**：BlackBox 让访客直接用真实 APK 当 dex location，ART 会沿
`OatFileAssistant::DexLocationToOdexFilename` 推产物位置 = `<apk目录>/oat/<isa>/<base>.odex`
（vdex 同目录同名）。以前这些路径被重定向映射进虚拟树 → ENOENT → ART 退化读 APK 内 dex，
**每次都纯解释执行**。现在两侧放行 `<apk目录>/oat`，拿回系统安装期已经做好的产物。

能拿到什么（按优先级回落，全部由 ART 自己决定，无需 Java 干预）：
1. **executable odex**（有编译代码）。条件是 class loader context（CLC）匹配。
2. **vdex-only**（`OatFileBackedByVdex::Open`，`IsBackedByVdexOnly()==true`）：没有编译代码，但含
   **已验证的 class status + quickened 指令 + type lookup 表**，dex 从 vdex 直接 mmap，
   省掉运行期 verify 和 APK 解压。CLC 检查对它**直接放行**，所以是确定性收益。
3. 都不可用 → 退回读 APK（也就是改动前的行为），无副作用。

`GetBestInfo` 的回落链（`oat_file_assistant.cc:678-720`）：apk 目录不可写（app 对
`/data/app/~~x` 确实不可写）→ `oat_` → `odex_` → `vdex_for_oat_` → `vdex_for_odex_`。
所以**不需要刻意隐藏 `.odex`**，CLC 不匹配时 ART 自己就会落到 `base.vdex`。

**CLC 为什么会不匹配**（决定能否吃到编译代码，不是本改动的必要收益）：
- 安装期 dex2oat 写入的 CLC（`DexoptUtils.getClassLoaderContexts`）只有「本 apk + uses-library + 父链」。
- 打开 base.apk 那一刻该 loader 的 `dex_path_list == nullptr`，运行期 CLC 就是 `PCL[]`
  → 与安装期一致，**能匹配**。访客的 parent 是 `BootClassLoader`（`ApplicationLoaders.getClassLoader`
  里 `baseParent = getSystemClassLoader().getParent()`，`LoadedApk` 建的时候 `mBaseClassLoader == null`），
  不贡献节点，也不影响匹配。
- 破坏条件只有两个，都会让 CLC 多一节 → `kOatContextOutOfDate`：
  ① `ApplicationInfo.sharedLibraryFiles` 里出现 `.apk`（`LoadedApk.makePaths` 把它插到
  outZipPaths **最前面**，base.apk 不再是第一个打开的 dex）——`SystemLibraryCompat.injectSystemLibraries`
  对 targetSdk<28 或声明 uses-library 的应用会这么做；
  ② `SystemLibraryCompat.ensureApacheHttpLoaded` 反射改 `ClassLoader.parent`（多一节父链）。
  二者都是条件触发，普通应用不触发。

**可执行性**：`/data/app/**` 不是 `LocationIsTrusted`，但普通 vapp 的
`only_use_system_oat_files_` 为 false（只有 `ProcessList` 对 embedded-dex 应用、或
privileged+OOB 应用才置 `ONLY_USE_SYSTEM_OAT_FILES`），所以 oat 可以按 executable 打开。

**两道上游闸门（2026-11-13 实测确认，比 CLC 更靠前，任意一道为真就完全拿不到编译代码）**：

1. **访客 APK 是 `FLAG_DEBUGGABLE` → PMS 永不编译到 verify 以上**。
   `PackageDexOptimizer.getRealCompilerFilter`
   （`services/core/java/com/android/server/pm/PackageDexOptimizer.java:648-679`）：
   `vmSafeModeOrDebuggable = isVmSafeMode() || isDebuggable()` → 为真直接
   `getSafeModeCompilerFilter(target)`，而 `CompilerFilter::GetSafeModeFilterFrom`
   （`libartbase/base/compiler_filter.cc:121-140`）把 `space/speed/everything` 及其 profile 变体
   **全部降成 `verify`**。注意这行判断排在 `isUsedByOtherApps`（→ `pm.dexopt.shared=speed`）
   **之前**，所以「访客 dex 被宿主加载」这条也救不回来；连 `cmd package compile -m speed -f` 也降级
   （实测 `dumpsys package dexopt` 输出 `[status=verify] [reason=cmdline]`）。
2. **宿主进程是 Java-debuggable → ART 整体忽略 AOT 代码**。
   `ProcessList.startProcess`（`services/core/java/com/android/server/am/ProcessList.java:1893-1900`）
   看到 `FLAG_DEBUGGABLE` 就置 `Zygote.DEBUG_JAVA_DEBUGGABLE`，
   `dalvik_system_ZygoteHooks.cc:207-210` → `runtime->SetJavaDebuggable(true)`；
   然后 `ClassLinker::ShouldUseInterpreterEntrypoint`（`art/runtime/class_linker.cc:3362-3405`）
   `if (runtime->IsJavaDebuggable())` 直接 `return true`（除非 JIT code cache 已含该 PC）
   —— **只信 JIT，不执行任何 AOT 代码**。连带 `OatFileBase::ShouldUnquickenVDex()`
   （`oat_file.cc:276-287`）为真 → vdex 被 unquicken，**连 quickened 指令这个确定性收益也没了**。

   → 所以 **debug 包测不出 AOT 收益，必须打 release 包**；访客 APK 若带 debuggable 标志
   （`generateApplicationInfo` 原样透传，项目不强制剥离）则无论宿主如何都只能拿到 verify。

**验证办法**：`GuestOatProbe`（`box-client/.../hook/env/GuestOatProbe.java`，在
`BClient.handleBindApplication` 里 `ensureApacheHttpLoaded` 之后调用）打 `GuestOatProbe` 标签。
**默认就输出**（只开 INFO 级；`setprop log.tag.GuestOatProbe VERBOSE` 才额外打 `getDexFileStatus`，
那个要读整个 APK，不能默认开）：
- `gate host-debuggable=<bool> guest-debuggable=<bool>`：上面两道闸门。任一为 `true` 时还会各跟一条
  `Log.w`（`host process is Java-debuggable: ART ignores AOT code` /
  `guest apk is debuggable: PMS will never compile it above verify`）。
- `dir <oat目录> readable=<bool> +x=<bool>`：oat 目录权限。**`oat/arm64` 是 `drwxr-x--x`(0751,
  system:system)，宿主进程不在 system 组 → `readable=false` 是正常的**（连 `/proc/self/root` 视图也一样）。
  所以探针不能 `listFiles()`（必然 `entries=-1`），只能按已知文件名 stat —— 目录有 `+x` 就够。
- `<base>.odex len=N | <base>.vdex len=N`：`-1` = 不存在。
- `status <apk> -> ...`（VERBOSE）：`DexFile.getDexFileStatus` 的输出。**注意它传 `context=nullptr`，
  CLC 校验被跳过，报 `kOatUpToDate` 不代表运行期真用上了。**
- `mapped <line>` 与 `oat mappings=N executable=M`：`/proc/self/maps` 里落在该 oat 目录的映射。
  **这才是唯一能证明「ART 真的用上了」的证据**：`base.odex` 出现 `r-xp` = 在跑编译代码；
  `executable=0` 时额外打 `oat is mapped but has no executable segment: vdex-level only`；
  一条都没有 = 退回读 APK。
  实测（release 用户设备、访客 debuggable）：只出现 `r--p` 的 `base.odex` 与 `rw-p` 的 `base.vdex`
  —— 正是 `verify` 过滤器 + debuggable 的解释器路线，重定向改动本身是生效的。
- `CLC risk: ...`：上面两个破坏条件命中时打印。

### 4.4 `hide/`（反检测的「视图层」）

**总原则：hide 只改「别人看到的视图」，绝不碰真实内存布局。** 任何会改变映射拓扑（VMA 数量、边界、
文件后备）的动作都属于「破坏性隐藏」，默认关闭 —— 这类动作会让所有按 maps 工作的扫描器
（GameGuardian 扫 A 内存、Frida 枚举模块、Unity 的 allocator 自检）看到**自相矛盾**的地址空间。

**策略：编译期常量，运行期没有开关（本次重构）**

`hide/hide_policy.{h,cpp}` **已删除**，整套 7 位掩码与策略机一起消失：`kHideMapsFilter` / `kHideMapsMerge` /
`kHideMapsCrossProcess` / `kHideMemoryReplace` / `kHideModuleDisguise` / `kHideFakeProp` / `kHideFakeBuild`、
`kDefaultHideFeatures` / `kMinimalHideFeatures` / `kHideAllFeatures`、`std::atomic<uint32_t> g_features`
（这些名字现在只作为历史出现在文档里，代码中一个都不存在）、
`normalize()` 两条不变量、`apply_hide_environment()`、`hide_features()` / `set_hide_features()` /
`hide_feature_enabled()` / `hide_features_to_string()`，以及 JNI `VMCore.native_setHideFeatures(int)` /
`native_getHideFeatures()` 与 `vmcore.c` 的 `Java_..._native_1setHideFeatures` / `..._native_1getHideFeatures`
**全部删除**。`hide/hide.h` 现在是唯一的公共头（`box_hide_*` 自由函数），能力集合无条件生效：

| 能力 | 落地文件 | 可关闭？ |
|---|---|---|
| `/proc/self/maps` 行过滤（隐藏 lib 名单，link 下发） | `hide/map_hider.c` | 否 |
| `dl_iterate_phdr` 伪装（只换 `dlpi_name`，不动 `dlpi_addr` / `dlpi_phdr`） | `hide/phdr_hider.c` | 否 |
| 系统属性取值伪造（3 个入口） | `hide/fake_prop.c` | 否 |
| `android.os.Build.*` 覆写 | `hide/fake_build.c`（JNI `native_fakeBuild()`） | 否 |

**已永久移除、不要重新引入**（不是「默认关」，是代码不存在了）：
- 相邻 VMA 合并（旧 `kHideMapsMerge`）—— 改写分区拓扑，检测方一眼看出；
- 内存段换匿名页（旧 `kHideMemoryReplace`，即整个 `hide/memory_hider.{h,cpp}`）—— 与 linker `link_map` 记账脱钩、不可 `dlclose`，实测长期 `replaced 0`，纯风险无收益；
- 跨进程过滤（旧 `kHideMapsCrossProcess`）—— 读别人进程 maps 的基本只有内存扫描器。

**同理被删掉的运行期开关**（别再找）：`box_hide_set_map_hider_enabled(bool)`、`box_io_set_path_trace_enabled`、
`box_syscall_set_all_executive_mem_syscall_hook` / `is_all_executive_mem_syscall_hook_enabled` /
`set_exec_mem_hook_installer` / `ExecMemHookInstaller` / `box_vm_set_all_executive_mem_*`、
`box_crc_file_redirect_enabled()`。**唯一幸存的是 `box_preload_is_enabled()`** —— 它是 `BOX_VPID` 的 env 门，
不是能力开关。

**`map_hider`**（`hide/map_hider.c`，846 行）：hook libc `read`（+ `close`/`lseek` 维护 fd 缓存），对
`/proc/self/maps`、`/proc/self/task/<tid>/maps`、`/proc/<pid>/maps` 的**读取结果**做**行过滤**（只删行）。
对外挂点（全是 `box_hide_*`）：`box_hide_set_maps_line_filter` / `box_hide_set_read_sink`（crc 用）/ `box_hide_set_fd_close_sink` /
`box_hide_has_map_read_hook` / `box_hide_has_fd_close_hook` / `box_hide_verify_map_view` / `box_hide_install_map_hider`。
**没有 `box_hide_set_map_hider_enabled`** —— 它和依赖它的整套 drain 机制（`drain_or_passthrough` / `collapse_output` /
`flush_pending_by_policy` / `drop_pending` / `pending_raw` / `flush_pending_verbatim`）已随 VMA 合并一起删除。
装不上时只 `LOGW("hide preload: map hider unavailable (0 hooks); maps stays unfiltered")` 降级。
- 过滤器在 read **热路径**上 → 必须无锁、不阻塞、不可再调 libc `read`。
- **fail-open 是硬要求**：`handle_line` 包在 `handle_line_guarded` 的 try/catch 里，转换失败就把该 fd
  标成 `broken` 并把原始字节原样交回（`mark_broken` 只 `LOGW` 一次）。宁可漏隐藏，也不能让调用方
  少拿到字节 —— 少字节会让解析器读半行/错位的 maps。
- **释放 stream 只 CAS 清自己那一格、不 delete**（`release_stream`，`:326`）：别的线程可能已取到这个裸指针
  在锁外读 `stream->smaps`，立即释放就是 use-after-free。
- **`read` 里任何分支都不许返回 0 冒充 EOF**：`hooked_read` 中「读内核期间 fd 被回收」的分支原本
  `return 0`，等于把刚读到的 chunk 吞掉并告诉调用方文件结束，扫描器会把只读了一半的 maps 当完整文件
  —— 现在改成把 chunk 原样 `memcpy` 出去。同理 `out.erase` 包了 try/catch（失败就 `clear()`，字节已拷出去）。
- 快路径（`hooked_read`，`:433`，判据在 `:445-451`）：行过滤器为 null、`g_read_sink` 为 null、且该 fd 无转换状态时直接 `passthrough_read`，一次 `readlinkat` 都不做。
- 锁序铁律（注释里写死，别动）：`classify_fd` 用裸 `readlinkat`；`lookup_stream` 不取锁；向内核发 `read`
  必须在锁外；`release_stream` 的 `delete` 在锁外。否则 ART CMC GC 的 userfaultfd 缺页路径锁序反转
  → `userfaultfd: MOVE ioctl seems unsupported` + SIGBUS。
- **`verify_map_view()` 自检**：三份快照 —— 原始（hook 外 `syscall(__NR_read)`）→ hook 视图 → 原始。
  **invariant：hook 视图里的每个 `start-end` token 必须在那两份原始快照里出现过**（被隐藏的行可以不出现，
  但不许凭空多出）。用两份是因为 maps 是活视图，两次读取之间随时有 mmap/munmap，只看一份会把新加载的
  模块误判成伪造区间。只在「两份都没有」时才 `LOGE` 并返回 false。read 不到 maps 视为环境限制 → 返回 true。
  （merge 已删除，原来「开 merge 就跳过自检」的分支已随之一并移除。）
  调用点：**①自动** —— `box_hide_install_map_hider()`（`:762`）装完 read/close/lseek 三个 hook 后自己跑一次
  `verify_map_view_impl()`（`:693`），失败只 `LOGE("map hider: self-check failed; memory view is inconsistent")`；
  **②外部** —— `link/link_hidden.c:78` 的 `apply_published()` 在发布新名单后调包了 try/catch 的
  `box_hide_verify_map_view()`（`:815`），失败只 `LOGE`，**没有降级开关可拨**。

**`phdr_hider`**：hook `dl_iterate_phdr`（优先 libc 符号 → `__loader_dl_iterate_phdr` → 从 libc 入口的 `b`
解目标），对**外部回调**隐藏本库目录与 `/virtual/cache|system`、`/files/.shim/` 下的模块；框架自己的
回调（**地址落在本库 PT_LOAD 区间内**）直通，否则 syscall 模块自己也扫不到访客 so。
判据是安装时用一次 `box_xdl_address_info` 拿到的 `dli_fbase` + `dlpi_phdr`/`dlpi_phnum` 算好的
`[g_own_low, g_own_high)`，每次回调一次整数比较（旧实现是 `dladdr` + 目录前缀比较，每个回调都要做
一次符号反查，而且 `dladdr` 只认 `.dynsym`）。这同时消灭了一个重入：
`xdl_addr` 缓存未命中时会枚举 linker 表 → 回到本文件 hook 的 `dl_iterate_phdr`，而那次枚举的回调
指针也落在本库区间里，于是直接透传、不再进反查。
`filtered_callback` 传给回调的 `size` 必须是**复制后的大小**（对方头文件更新会导致回调读越界）。
**没有开关了**：伪装无条件生效（旧「关掉时不碰 `dlpi_name`」的分支已删除）。
安装：`box_hook_installer_t installer = BOX_HOOK_INSTALLER_INIT;` + `box_hook_installer_init(&installer, "libc.so")` → `box_hook_installer_hook(&installer, "dl_iterate_phdr", &hooked_iterate, g_original, /*force_inline=*/true)`；
失败退路 `box_xdl_linker_sym("__loader_dl_iterate_phdr")`（**不是** `dlsym(RTLD_DEFAULT, ...)` /
`dlopen("ld-android.so")` —— 那两条在独立命名空间里都被拒） / 从 `box_xdl_system_sym("dl_iterate_phdr")`
入口 `decode_branch_target`，
再走 `box_hook_Install{"__loader_dl_iterate_phdr", "ld-android.so", target, &hooked_iterate, &box_hook_publish_to_slot, &g_original, /*force_inline=*/true}`（`:189-197`）→ `box_hook_install(request)`（`:198`）；
全失败只 `LOGW("hide: hook dl_iterate_phdr failed; module list stays visible")`。

**`fake_prop` / `fake_build`**：hook 属性**取值**入口 + JNI `SetStaticObjectField` 覆写
`android.os.Build.BRAND/MODEL/DEVICE`（JNI 写 final 字段合法）。**两项都无条件生效**（旧 `kHideFakeProp` /
`kHideFakeBuild` 门控已删除）。`fake_build.c` 的默认表：`BRAND`/`MANUFACTURER` = `samsung`、
`MODEL` = `SM-F9560`、`PRODUCT`/`DEVICE`/`BOARD` = `q6q`、`HARDWARE` = `qcom`；入口 `box_hide_apply_fake_build(JNIEnv*)`（`:27`）。

`fake_prop` 只 hook 三个**取值**入口，且**不接管 `__system_property_find`、不自造 `prop_info`**：
`__system_property_get`、`__system_property_read`（读接口，`name` 可传 null 时靠原始
`read_callback` 现问名字）、`__system_property_read_callback`（套一层回调按名字替换，serial 原样透传）。
`find` / `serial` / `wait` / `foreach` / `find_nth` **一律不动**，交出去的永远是真正的 `prop_info`。
理由（这是两轮崩溃后的最终结论，别再改回去）：把表项当 `prop_info*` 返回是类型混淆面 ——
`__system_property_serial` 在本机**根本装不上**（Dobby 要 16 字节补丁空间，日志是
`skip __system_property_serial: function too small for a 16-byte patch (would clobber neighbour)`），
所以任何绕过我们 hook 去读那个假结构体的调用方都会按 bionic 布局解析别人的字节；`wait` 更糟，
它把 `&pi->serial` 交给 `__futex_wait`，对非共享内存地址等是纯死等。
代价是已知盲区：`foreach`/`find_nth` 遍历仍看到真实值（只「看到真机型」，不会崩）。

- **值复制的字节数必须复刻 bionic**：`__system_property_get(name, value)` **没有长度参数**，调用方
  缓冲区开多大全由「真实值多长」隐含决定，bionic 只写 `strlen+1`（不补齐、属性不存在只写 1 字节）。
  所以 `copy_value` 里**不许用 `strncpy`**（它会补齐到满 `dest_size`），只能 `strnlen` + `memcpy` + 单 NUL。
  写满 92 字节会直接写穿调用方那个小栈数组 → `F libc : stack corruption detected (-fstack-protector)`
  → SIGABRT，而且崩溃点落在**调用方**的 canary 校验上、栈里没有我们的帧。详见 §5.7P。
- **读路径无锁**：`FakeProp` 用 `version` 做 seqlock 标记（奇数 = 正在改写），读者一次都不碰
  `writer_mutex()`。这不是性能优化而是正确性要求 —— fork 后子进程只带走一条线程（锁若被别的线程
  持有则永远解不开），信号处理/ART 崩溃路径打断的很可能就是持锁线程（同线程重复加 `std::mutex`
  是 UB，实测自死锁）。表项地址固定、定长数组，读者只可能读到「旧值」或「写一半的值」，不会越界。
- **hook 体内不许打日志**：liblog 判级别时自己就读系统属性，等于递归回调；trampoline 还没发布时
  递归是无界的（爆栈）。所有 LOGx 只在 `set_fake_property`/`do_install` 里、且**一律在锁外**。
- 伪造值的长度应与真实机型同量级（默认表最长 8 字节 = `SM-F9560`）；塞明显更长的值会重新
  引入上面那类崩溃。`box_hide_set_property` 只有 `BOX_HIDE_MAX_FAKE_VALUE_LENGTH`（= `PROP_VALUE_MAX` 92）这个硬上限，**没有**
  也不会去和真实值比长度 —— 默认表是在 `do_install()` 里、hook 装好之前就写进去的，那时
  `g_get` 还是空，任何「比真实值长」的检查在启动路径上都不会触发，属于假诊断。

**初始化顺序（`hide/hide_init.c` 的 `box_hide_preload_init()`）—— 只剩三步，全是无条件**：

```
install_map_hider()        ① hook read/close/lseek + 末尾自动 verify_map_view_impl()
                            0 个 hook 时 LOGW("hide preload: map hider unavailable (0 hooks); maps stays unfiltered")
        ▼
install_fake_prop_hooks()  ② 三个取值入口
        ▼
own_library_dir()          ③ dladdr 求本库目录（rfind('/')）
        ▼
install_phdr_hider(dir)    ④ dl_iterate_phdr 伪装
```

没有 `apply_hide_environment()`、没有 memory hider、没有任何策略门控 —— 每一步都必然执行，
日志只反映「装成功 / 装失败」，不再有「被策略跳过」。

### 4.5 `syscall/`（应用 SO 里的 `svc #0` 观察点）

**只做一件事**：把应用 SO 里的 `svc #0` 站点找出来装 Dobby instrumentation，让其它模块在 raw syscall
层看到/改写进程行为。流程图见 `syscall/logic.md`。

分层（**只允许单向依赖**）：`BinarySyscallFinder`（AArch64 机器码识别 svc + 回溯 x8 的 movz/movk/movn）
→ `syscall_scan`（机制：maps、可执行区间、扫描、`PatchGuard`）→ `hooks/`（语义：目前只有 mprotect 扫描）
→ `syscall_hook`（策略：位图分派、加载监听、按消费者插桩）。

**关键事实与规则**
- **只插桩应用 SO**：`libc.so` 等被 `is_system_library_path()` 排除。应用调 `openat()/read()` 走的是 libc
  内部的 svc，**永远不会命中**；只有应用 so 自己内联的 `svc #0` 才会触发。
- **安装策略 = 只插桩「现在就有消费者」的号**（`0.8.4-W` 起，`hook_syscall_site`:314）：
  `instrument_all_sites_enabled()` 为假时，静态解不出的号（`syscall_number < 0`）直接 `return true`，
  `!is_syscall_intercepted(nr)`（`:325`）也 `return true`。`on_syscall_instruction`(:338) 是唯一决策点
  —— 读 `x8` → `is_syscall_intercepted(nr)`(:346) → 真才走 mprotect / `dispatch_svc_observers`。
  `register_svc_observer`(:883)、`is_syscall_intercepted`(:874)。
  **为什么不是全量**：全量插桩会改写应用 so 里每一个 svc 站点的字节，Mod / 加固壳按 AOB 特征扫描
  （`expected 1 match, found 0`）就会失败 → 后续 patch 落错位置 → 数秒后 SIGSEGV（§5.7C）。
  全量插桩的 A/B 开关已删除，现为固定「按消费者插桩」。
- **就绪判据必须是 `is_library_linked()`**（`syscall_scan.c::find_library_match`，一次
  `box_xdl_iterate(..., XDL_FULL_PATHNAME)` —— 底层仍是 `dl_iterate_phdr`，需要 linker 锁，返回即加载结束），
  不能用「maps 里出现执行段就 patch」：「等 linker 可见」这条假设已被真机推翻过一次，但**直接按 maps
  可执行段 patch 更糟**（会把还在自解密/校验的库改坏）。
- **安装前四道校验**（`instrument_with_checks`）：4 字节对齐 → 16 字节窗口（`kInstrumentPatchSize`）落在
  **同一** r-x 映射内 → `prepare_code_page_for_patch`(:843) 预演 mprotect 加写并恢复（MAP_SHARED 只读页
  会 EACCES，Dobby 的 memcpy 不检查返回值）→ `PatchGuard` 串行化 `DobbyInstrument` → 前后
  `read_self_memory`(:805) 对比 4 字节，静默失败则撤销登记。
- 读内存**一律** `read_self_memory`（raw `process_vm_readv`；不用 libc 版本，因为 crc hook 了它）。
- 扫描 fail-closed：`scan_memory_range` 要求区间无空洞、可读、（默认）可执行，否则一个站点都不扫；
  内部按 64KB 分块读，`kScanLookBehind=64` 字节供跨块 x8 回溯。
- 排除目录由 `box_syscall_is_framework_owned_directory()`（`syscall/syscall_scan.c:109`）按**目录**判定：
  `/virtual/cache/`（插件解包目录）、`/virtual/system/`、`/files/.shim/`。按目录而不是文件名
  （插件名由用户自定，可能与访客 so 重名）。⚠️ 曾为对抗某个检测器给 `/virtual/cache/` 开过例外，
  **已按要求整段撤销**；框架目录不扫描是既定行为。副作用：检测 so 若落在框架虚拟化目录里就不会被插桩。
- 观察者表 `BOX_SYSCALL_MAX_SVC_OBSERVERS`=16（`syscall/syscall.h:65`）；位图 `BOX_SYSCALL_MASK_BITS`=512（`:66`）；库里加载观察者 `BOX_SYSCALL_MAX_LIBRARY_LOAD_OBSERVERS`=4（`:67`）；编译期宏 `BOX_SYSCALL_ALL_EXECUTIVE_MEM_HOOK`（**默认 0**，见下一节）。
  表满时 `register_svc_observer` 返回 false 并 LOGW。
- 模块正常时**完全静默**：只保留 LOGE 与真正的异常 LOGW（Dobby 安装失败、区间不可读不可执行、
  visitor 未注册、worker 超时、request 无匹配 so 等）。排障要看流程日志时用
  `git show d89ec25:.../syscall_hook.c`（`0.7.95` 之前带诊断日志）。
- **代价**：被插桩的 svc 站点每次多一次 Dobby relay（保存/恢复整组寄存器）+ 一条位图查询。当前默认
  配置下**没有消费者**（open 日志已删除、crc 默认不注册），实际开销为零。`mprotect` 那条自
  **`0.9.31-W` 起重新变回「默认不装」**（见下条）。
- **`BOX_SYSCALL_ALL_EXECUTIVE_MEM_HOOK` 已改回默认 0（`0.9.31-W`，`syscall/syscall.h:83`）**：
  打开时 `box_syscall_install_hooks()`（`syscall/hooks.c:15`）会无条件
  `mark_syscall_intercepted(__NR_mprotect)` + `box_syscall_install_mprotect_hook()`，于是
  **每次 `mprotect(+X)` 都跑 `scan_before_exec_grant()`**：一遍全量 `/proc/self/maps`
  （`box_syscall_query_memory_range`）+ `box_syscall_scan_memory_range`（内部**再**解析一遍 maps）
  + 按 64KB 分块 `process_vm_readv` + 逐 4 字节找 `svc #0`。而观察回调
  `syscall/mprotect.c::observe_syscall_site()` 是**空壳**（`(void)` 三个参数后 `return true`），
  **扫出来的站点直接被丢弃** —— 纯粹的白跑。ART 的 vdex/JIT、linker 重定位、Unity 自解压
  都会在启动期大量 `mprotect(+X)`，这笔钱全落在访客 bind 的同步路径上。
  历史对照：`0.7.86`（`40003c6`）里对应的是运行期 `std::atomic<bool>
  all_executive_mem_syscall_hook{false}`，即**默认关闭**；C 化时语义被改成「编译期无条件打开」，
  这是一次行为回归。**打开它的第二个副作用**：`load_tracking_needed()`（`syscall_hook.c:97`）
  = `any_intercepted_syscall() || any_library_load_observer()`，前者因 mprotect 恒真 → 每次
  dlopen 都 `record_pending_load` + `instrument_return_site` = **改写调用方（应用 SO）的返回点
  字节**，正是 §5.7C 的 AOB 特征码扫描失败成因。
  要重新打开：改 `syscall/syscall.h:83` 的常量重编，**不要**指望运行期 API（§4.9.3 已把那些开关全删）。
- `mprotect` 的 libc inline hook 安装点（`syscall/mprotect.c::box_syscall_install_mprotect_hook`）：
  编译期开关关闭时**整段 `#if` 掉**，`force_inline=true` 的 `box_hook_install()` 调用点、
  `observe_syscall_site()`、`scan_before_exec_grant()` 一起消失（`#if
  BOX_SYSCALL_ALL_EXECUTIVE_MEM_HOOK` 包住，`mprotect.c:41`/`:52`）。
  开关打开时的历史坑仍要记住：`DobbyHook(mprotect)` 在某些机型上「一次运行成功、下一次以地址 0
  调 mprotect 崩在 `DobbyCodePatch+208`」，所以 `install_mprotect_hook()` 里保留了
  `box_hook_slot_available` 幂等检查 + `dlsym(RTLD_DEFAULT, "mprotect")` + `query_memory_range`
  校验可执行，三条任一不满足就只 LOGW 不装。
  **旧的那一整套运行期开关全部删除**：`box_syscall_set_all_executive_mem_syscall_hook` /
  `is_all_executive_mem_syscall_hook_enabled` / `set_exec_mem_hook_installer` / `ExecMemHookInstaller` /
  `box_vm_set_all_executive_mem_syscall_hook` / `box_vm_is_all_executive_mem_syscall_hook_enabled`。
- `syscall/hooks/open.cpp`：**整个文件已删除**（`0.8.24`，连带 `syscall/hooks/` 子目录一起没了），没有空壳残留。它曾登记 `__NR_openat`/`__NR_openat2`
  的 svc 观察者并打印 `open: openat at 0x...`；会为打印给应用 SO 的 openat 站点插桩（破坏完整性校验 /
  AOB 扫描），已整体移除。**不要重新加回来，也不要改成 hook libc `open`**：后者会影响 bionic 的命名空间
  解析，且与 io 的重定向打架。

### 4.6 `crc/`（对抗 libc/art 完整性校验）

> **当前状态：未注册 —— 而且源码里连注释行都没有**。`preload.c:41` 的 `register_builtin_modules()`
> 只注册 `link`(0) / `hide`(100) / `io`(200) / `syscall`(300) 四个；`crc` 那一行**彻底不存在**（不是注释）。
> crc 代码仍完整编进 `libvmpreload.so`（`BOX_CRC_SOURCES` 7 个 `.c` 一个不少），默认不初始化。
> **要启用**：在 `register_builtin_modules()` 里新增
> `box_preload_register_module("crc", &box_crc_preload_init, 400);`（400 最合适：它依赖 hide 的 `read` hook
> 与 io/syscall 的既有 hook 布局）。历史上 `BOX_CRC_DISABLE=1` 已随 env 精简移除；
> `box_crc_file_redirect_enabled()` 这个运行期查询函数也已删除。
> **头文件只有 `crc/crc.h` 一个**（`box_crc_*` 自由函数）—— 旧的 7 个 `crc_*.h` 已合并。

检测方套路：从 maps 找模块基址 → 读内存算 CRC →（或用 raw svc 读磁盘文件）→ 与磁盘逐字节比。

**为什么是「磁盘侧为主」而不是双向对等（必须理解，否则会改回去）**
设某段可执行内存真实字节为 P（被 Dobby 打过补丁），磁盘上是 D。旧实现把 `/proc/self/mem` 的读数换成 D、
镜像文件填成 P，检测方分别走两条通道各读一次就得到 D ≠ P —— 不需要任何额外信息就拿到了「内存与磁盘
不一致」的结论，比不伪装还糟。而内存侧**根本挡不住**：检测方可以直接解引用 `region.start` 算 CRC，
没有 syscall 可拦。所以内存事实只能承认是 P，唯一自洽的策略是让**磁盘侧也输出 P**。

| 情况 | 磁盘侧 | 内存侧 |
|---|---|---|
| 镜像容器就绪 | 读到 P | 不改写，就是 P |
| 容器建不起来（memfd + 临时文件都失败） | 读到 D | 改写内存读数为 D |

判据是 `box_crc_image_container_active()`（声明 `crc/crc.h:173`，实现 `crc_snapshot.c:721`），`box_crc_sanitize_memory`（`crc_image.c:945`）与 `box_crc_touches_image`（`:916`）共用它。
**新代码若要判定「要不要伪装内存」，必须走这个函数。**

**四条通道（按检出力从强到弱）**
1. **磁盘 → 内存**（`crc_snapshot` + `crc_filehook`）：为每个被索引模块生成「内容 = 当前活内存」的镜像
   文件，把对目标模块文件的只读打开重定向过去。先整份写磁盘文件（大小/ELF 头/程序头/节表不变），
   再用活内存覆盖**所有** `PT_LOAD`（可写段也覆盖，检测方从文件读 GOT 才有意义），按 `p_filesz` 截断。
2. **fd / 路径身份**（`crc_viewhook` + `io/view_filter`）：镜像 fd 的内核身份不是模块文件，一次 `fstat`
   或 `readlink` 就能拆穿。四条修正 —— `fstat`/`fstatat(AT_EMPTY_PATH)`/`statx` 归还真实模块 stat、
   `readlink` 归还真实模块路径、`stat(镜像路径)` 同上、`getdents64` 藏掉 `.artwork` 与 `.art_cache_*`。
   判定分两级：先比 `size == file_size + kImageSlackBytes`（一次整数比较，不发 syscall），命中才裸
   `readlinkat` 确认。
3. **raw svc 层**（`crc_svcbridge`）：应用 so 的 svc 站点 + 匿名跳板页改写 + gate 里换路径/伪造身份。
4. **内存 → 磁盘**（`crc_image` + `crc_memread`，**仅兜底**）：只对容器建不起来的模块生效。

- **刻意不做**：不映射影子 libc、不改 `link_map`/`DT_DEBUG`/`r_debug`、不改 maps 视图、不伪造 libc.so
  文件。只动「读到的字节」与「fd / 路径的身份」。原因见 `crc/README.md` 的对照表。

**关键约束（踩过的）**
- 默认目标模块 = **`libc.so,libart.so`**（`crc_image.c` `load_filter()`；历史上由 `BOX_CRC_MODULES` 覆盖，现固定）。
- **不保留常开 fd**：检测方会枚举 `/proc/self/fd`，只要有一个「大小等于 libc 且以 ELF 头开头」的 fd 就判成
  活内存镜像。磁盘字节每次 `open`→`pread64`→`close`；批量搬运用 `ImageReader`（一次 open、多次 pread、
  析构 close）。
- 镜像文件名 `<cache>/.artwork/.art_cache_<pid>_<idx>.bin`（子目录规避只扫一层的目录检测）；memfd 名
  `art-cache`。解析这个命名不要用 `sscanf`（热路径）。
- **镜像重建必须节流**：`refresh_image_file()` 原来每次命中都整份重建（libart 几十 MB），检测方循环 open N 次
  = N 次全量 pwrite，命中路径直接卡死。现为 `kMinRefreshIntervalNs = 250ms` + `SnapshotSlot::last_refresh_ns`
  原子快路径（锁外读，取锁后再复查）；`ready`/`filled` 也是 `std::atomic<bool>`。
- `fill_image_locked()` 磁盘段优先 `copy_file_range`，失败退回 pread+pwrite；PT_LOAD 写计划
  （`s_plans[kMaxImageRanges]`）建一次缓存。
- **区间表是「三缓冲 + 每块独立读者计数」的不可变快照**（`crc_image.c` 的 `ImageTable` /
  `std::atomic<uint32_t> g_reader_count[kTableCount]` / `TableRead` / `publish_table`）。热路径用 `TableRead`
  护栏（自增计数 → 复查活动下标**与 `g_generation`** → 都没变才用；只比下标有 ABA）。表在 `.bss`。
  ⚠️ **必须三块不是两块**：读者持护栏期间要跑 `pread64`，几十 MB 的模块可能持续几十毫秒。双缓冲下写者
  等不到读者就只能二选一 —— 长时间阻塞在 hook 路径上，或带着未归零的计数覆盖。三块下写者总能挑到没人读
  的那块；实在都被占着就让本次发布**失败**（`crc: no free index buffer, ...`），索引保持原样。
  `publish_table()` 因此返回 `bool`。
  ⚠️ `image_module_at()` / `image_ranges()` 返回**内部指针**，只在当前调用栈内有效；要交给内核、要跨调用、
  要进 `pthread` 都得先 `copy_image_module()` / `copy_image_module_path()` / `copy_image_ranges()`。
  长期缓存靠 `image_generation()`（每次发布 +1）判断失效。
- **匿名 svc 跳板桥**（`crc_svcbridge`）：检测方可能不经过应用 so 的 svc 站点，而是自己 mmap 一页写
  `orr x8,xzr,x6; svc #0; ret` 再 mprotect 成 r-x 调用。唯一可观察时机是那次 mprotect → 确认页首 12 字节
  特征后改写成 `ldr x16,#8; br x16; <gate>`。gate 里换镜像路径 / 伪造 fd 身份。
  - `patch_stub_page` 改写完**必须** `mprotect(PROT_READ|PROT_EXEC)` 还回去（曾留在 rw → 检测方调用跳板
    必 SIGSEGV，等于暴露）。
  - gate 的 asm **保持 `bl` + 显式恢复 `sp`**，不要「优化」成尾调用 `b`：栈参数占 `[sp,#16)`，尾调用会让
    这块参数区留在栈上，相对 sp 寻址的调用者会读到错位数据。
  - `collect_svc_site` **必须放行 `syscall_number == -1`**（检测方把号放 x8，静态解不出）。
  - `on_probe_svc_site` 的语义 = 框架的 `on_syscall_instruction`：`is_syscall_intercepted(nr)` 快路径 →
    `__NR_mprotect` 先 `hooks::on_mprotect_syscall` → `dispatch_svc_observers`。**不要写成自定义 switch**：
    `DobbyInstrument` 对同一地址只成功一次，crc 抢在 syscall 模块之前装上时，框架的其它观察者必须继续生效。
  - 站点安装**复用框架的四道校验**，不要只调 `DobbyInstrument`。
  - `remember_patched_site()` 对**失败也记**（框架已装时我们一直拿 `RS_FAILED`，不记就每轮白刷日志）；
    `kMaxPatchedSites = 256`，site 表从尾部往前扫（新站点总在尾部）。
- 已注册 8 个 svc 观察者：`mprotect`、`pkey_mprotect`、`openat`、`openat2`、`newfstatat`、`fstat`、`statx`
  （`crc_svcbridge` 7 + `crc_filehook` 1）。gate 还直连处理 `__NR_getdents64`（补读循环 +
  `box_io_filter_dirent_buffer`）。`syscall/syscall.h` 里的 `kMaxSvcObservers = 16` 是硬上限。
- `crc_filehook` 的 `match_module()` 只对 `via_map_files` 走 `newfstatat`，普通路径靠 basename + 精确路径
  两级判定（有意的省 syscall 设计，别顺手改）。相对路径先读 `readlink("/proc/self/fd/<dirfd>")`
  （去 ` (deleted)`）拼绝对路径；`AT_FDCWD` 的相对路径不处理。
- 镜像文件承载目录按可写性逐个尝试 `$TMPDIR/$TMP/$TEMP/$HOME/EXTERNAL_STORAGE`；preload 早期这些环境
  变量还没被 `ActivityThread` 设上时，从 `/proc/self/maps` 反推 `/data/data/<pkg>/{cache,files,code_cache}`。

**加载时同步插桩（整套机制的关键一环，改前必须先读懂）**
检测方的套路是：在自己的 constructor / JNI_OnLoad 里 mmap 一页匿名内存、写入 `orr x8,xzr,x6; svc #0; ret`、
mprotect 成 r-x，然后**几十毫秒内**就通过函数指针发 `openat2` 读 libc.so。它建跳板到首次调用之间只隔几十条
指令，crc 原来的两条异步路径都抓不到：① `stub_watchdog_main` 轮询 maps（最早 50ms 一轮）；② 框架的
`scan_after_load`（要等 syscall 模块的加载监听命中同一个 so）。
注意 Android 的 linker 是在 dlopen **内部**跑 DT_INIT / DT_INIT_ARRAY 的，所以这个返回点是在 so 的
constructor **之后**；它真正挡住的是「调用方拿到句柄之后的第一件事」，对 JNI 库就是 JNI 注册 + 那次
Java → native 调用（毫秒到秒级），比轮询确定得多。
**实现**：`syscall_hook.{h,cpp}` 的 `register_library_load_observer(LibraryLoadObserver)`
（表容量 `BOX_SYSCALL_MAX_LIBRARY_LOAD_OBSERVERS = 4`，与 svc 观察者同样的「先写表项再 release 递增计数」发布方式），
在 `on_load_return` 里于 `scan_after_load` **之前**同步分发 —— 那一刻 linker 已完整发布该 so、而调用方才刚
拿到句柄。crc 侧注册 `on_library_loaded`：判 `is_app_so_path` → `instrument_library(path)`（先
`add_image_module` 进镜像、再 `scan_exec_ranges` 装 mprotect/openat/openat2/newfstatat/fstat/statx 站点）→
顺手 `sweep_anonymous_stubs()`。于是检测方那次建跳板的 `mprotect` 会在执行前同步被拦下改写，完全不靠调度。
`install_svc_bridge()` 末尾还会先对**已加载**的库同步跑一次 `instrument_probe_modules()`。
并发：`g_scanned_libraries` / `g_sites_instrumented` / `g_patched_sites` 会被巡检线程与 dlopen 返回点线程
同时访问，统一由 `std::recursive_mutex g_instrument_mutex` 串起来（递归是因为 `collect_svc_site` 里可能再进
`instrument_library`）。
⚠️ 别把这条同步通知挪到后台线程去「减轻主线程负担」：它挡着的正是检测方启动流程，挪走就回到原来那个
抓不到的窗口。

**其它已落地的细节**
- `add_image_module()` 由 `crc_svcbridge` 在插桩应用 so 后调用（`instrument_probe_modules` 里
  `g_scanned_libraries.push_back` 之后、`scan_exec_ranges` 之前）。理由：Dobby 改写了那个 so 的可执行段，
  检测方拿它的磁盘内容与活内存比 CRC 就能发现。注册完立刻 `ensure_image_container()`。
- **视图修正层**：`io/view_filter.{h,cpp}` 提供四个过滤器（`FdStatFilter` / `FdStatxFilter` /
  `PathViewFilter` / `DirentHideFilter`），`crc_viewhook.c` 是唯一注册者。`io/hooks_stat.c` 有
  `hooked_fstat`；`io/hooks_dir.c` 有 `hooked_getdents64`。
  ⚠️ `hooked_getdents64` 的 `force_inline` 已改回 `false`（`io_install.c:70`），即 libc `readdir` 内部的
  直接调用**不再**被拦 —— 目录遮蔽只在应用 so 经 GOT 调 `getdents64` 时生效。
- **`filter_dirent_buffer` 返回 0 不等于 EOF**：某一批可能全被隐藏。两处调用点（`hooked_getdents64` 与
  gate 的 `__NR_getdents64` 分支）都是**补读循环**，`io::kDirentFilterRetries`（8）轮用尽才当 EOF。
  直接返回 0 会让应用自己的目录少一截 —— 副作用外泄比不隐藏更容易被发现。读文件名必须压在记录边界内
  （`d_reclen` 后的填充未必是 NUL），超长名字老实当「不隐藏」，不为此上堆。
- **`sanitize_memory` 读失败不再清零**（原来 `memset(out,0,...)`）。清零是自证：真实进程里这段内存不可能
  整片是 0。保留原字节最坏只是这次没伪装成功。
- **容器就绪时不再装 `crc_memread` 那套 libc inline hook**：`install_memory_hooks()` 先调
  `every_module_has_container()`（内部会补一次 `ensure_image_container`），全就绪就直接返回。理由：
  `sanitize_memory` 对 `image_container_active()` 的模块一律跳过，那套 hook 对结果零影响，却会在 libc
  **可执行段**留下 read/pread/preadv/readv 的入口补丁 —— 正是检测方逐段 CRC 抓到的东西（实测 13 项里
  0xd5000 那段就是它）。容器没建起来的模块仍需要兜底，所以判据是「全部就绪」而不是无条件跳过。
  `crc_init.c` 顺序因此为：`prepare_images()` → `prepare_image_files()` → `install_memory_hooks()` →
  `install_file_hooks()`（容器必须在判据之前就绪）。

### 4.7a native 层 C 化（`0.9.6` 起）—— 改 native 代码前必读

`Bcore/box-native/src/main/jni/` 与 `Bcore/src/main/jni/` **已从 C++20 全面改为 C11**（`-std=gnu11` +
`_GNU_SOURCE`）。规范见 `Bcore/box-native/src/main/jni/C_STYLE.md`，下面是会导致编译失败或行为偏差的硬约束。

**规模**：59 个 `.c` / 约 21150 行；只剩 **4 个 C++ TU**（桥接层，共约 1235 行），其余全是 C。

**4 个 C++ 桥接 TU（唯一例外，不得再增加）**：

| 文件 | 原因 | 编到哪 |
|---|---|---|
| `jni/hook/lsplt_bridge.cpp` | `lsplt.hpp` 是 C++（`std::vector` / `std::string_view`） | 独立 STATIC 库 `box_lsplt_bridge`，再链进 vmpreload |
| `jni/lsplant/lsplant-bridge.cpp` | `lsplant.hpp` 的 `InitInfo` 含 4 个 `std::function` | vmcore |
| `jni/lsplant/lsplant-helper.cpp` | 解析 ART 符号 + 组装 `InitInfo`（含 lzma 解压 AOT） | vmcore |
| `jni/lsplant/lsplant-unhook-guard.cpp` | opaque JNI id 下的 `UnHook` 绕行层 | vmcore |

这四个只做「C 结构体 ↔ C++ 类型」转换，对 C 侧只暴露 `extern "C"` 的 `box_*`（声明在
`hook/lsplt_bridge.h`、`lsplant/lsplant-bridge.h`，这两个头本身能被 C 编译）。
**只有 `lsplt_bridge.cpp` 编成独立 STATIC 小库 `box_lsplt_bridge`**（为了让 vmpreload 的 C 侧保持
纯 C 语义与 C PCH）；lsplant 的三个直接作为 vmcore 的源文件 —— vmcore 本来就必须链 `lsplant::lsplant`
（C++ 库），抽库没有隔离收益。桥接 TU 一律不进 `target_precompile_headers`（C 的 PCH 不能被 C++ TU 复用）。

**两个 CMakeLists 的链接语言**：`Bcore/box-native/.../CMakeLists.txt` 里 vmpreload 源文件全是 `.c`，
CMake 默认会用 C 驱动链接，**漏掉 libc++_shared/libc++abi**（桥接 TU 需要），所以显式设了
`set_target_properties(vmpreload PROPERTIES LINKER_LANGUAGE CXX)`。加新的桥接文件时别删这行。

**宿主 `libbmlink.so` 需要编 `config/config.c` + `common/containers.c`**：旧 C++ 版
`box_config_LibrarySets` 是纯 header（`std::vector` 模板 + inline `empty()`），`bmlink.c` 从不链 `config.c`。
C 化后 `box_config_library_sets_init/_free/_is_empty` 变成 out-of-line 函数、`box_name_list_t` 的实现在
`containers.c`，所以 `Bcore/src/main/jni/CMakeLists.txt` 必须把这两份一起编进 bmlink。**不产生两份 Config
快照互相看不见的问题**：`:black` 只加载 `libbmlink.so`、从不加载 `libvmpreload.so`。

**标识符风格**（`C_STYLE.md` §3，已全库执行完毕，新增代码必须遵守）：
`Module::method()` → `box_<模块>_method()`；类型 `box_<模块>_<名词>_t`；枚举值 `BOX_<模块>_<组>_<值>`；
编译期常量用 `BOX_*` 宏；文件级全局 `g_snake_case`；文件内私有函数 `static` + snake_case。
**禁止** Google C++ 风格的 `kFoo`、PascalCase 类型名、camelCase 结构体字段/局部变量（全部已改完，
回归检查用：剥注释后 grep `\bk[A-Z]`、`\b[a-z][A-Za-z0-9]*[A-Z]`）。
例外：`hooked_<libc 函数名>` 保持原名（被 hook 的实现），JNI 的 `Java_*` 导出符号逐字符不变
（vmcore 4 个 / bmlink 10 个 / lsplant 3 个，**改名即崩溃**，因为全仓无 `RegisterNatives`）；
`VMCore` 这个 PascalCase 也只允许出现在 JNI 导出符号与 `#define VMCORE_CLASS` 里
（`vmcore.c:29`），其余位置没有第二处例外。

具体改过五批，最后一批是终审扫出来的：`syscall/BinarySyscallFinder.{h,c}` 的
`SvcCodeBuffer` → `box_syscall_code_buffer_t`、`SvcCallback` → `box_syscall_svc_callback_t`、
`search_syscall_buffer` → `box_syscall_search_buffer`、
`is_control_flow_instruction` → `box_syscall_is_control_flow_instruction`、
`is_function_terminator` → `box_syscall_is_function_terminator`、
`is_short_function_head` → `box_syscall_is_short_function_head`、
`has_terminator_in_head` → `box_syscall_has_terminator_in_head`（连带 5 个文件）。
终审的扫法：`grep -rhoE "\}\s*[A-Z][A-Za-z0-9]*\s*;|typedef [a-z_]+ [A-Z][A-Za-z0-9]*"` 找残留
PascalCase typedef（只剩 `VMCore`）；`awk` 先剥 `//` 与 `/* */` 再搜 `\bk[A-Z]` 找残留 `kFoo`（已归零）。

**容器替换**（`C_STYLE.md` §4）：

| C++ | C |
|---|---|
| `std::vector<uint8_t>` | `box_buf_t`（`common/containers.h`，倍增 realloc，`box_buf_cstr()` 会补 `'\0'`） |
| `std::vector<std::string>` 名单 | `box_name_list_t`（定长二维数组，上限即线格式上限） |
| `std::unordered_set<std::string>` | `box_strset_t`（开放寻址；`BOX_STRSET_MAX_KEY` 只 256 字节，**so 路径普遍更长，别拿它存路径**） |
| `std::mutex` / `std::lock_guard` | `pthread_mutex_t`；`goto done;` 单出口 |
| `std::call_once` / `Hook::Once` | `pthread_once` / `box_hook_once_t` + `BOX_HOOK_ONCE_INIT` |
| `std::condition_variable` | `pthread_cond_t` + `pthread_condattr_setclock(CLOCK_MONOTONIC)` |
| 带默认构造的全局对象 | `BOX_HOOK_SLOT_INIT` 等静态初始化宏（C 没有构造函数） |

**几处不能机械照搬、容易写错的地方**：
- `JNIEnv` 在 C 里是 `const struct JNINativeInterface*`：`AttachCurrentThread` 要 `JNIEnv**`，**不能**
  像 C++ 那样强转 `void**`；而 `GetEnv` 形参是 `void**`，仍需强转。
- `link/link_shm.c` 的 SPSC 环靠 `atomic_load_explicit(..., memory_order_acquire)` /
  `atomic_store_explicit(..., memory_order_release)` + `fetch_add(relaxed)` 维持，换成
  `volatile` 或 `__sync_*` 会破内存序。
- `io/` 里所有路径函数必须走裸 syscall（`common/syscall_util.c` 的 `sys_*`）：io 模块 hook 了
  `readlinkat` / `open` 等，走 libc 会被自己的重定向绕回去。
- `crc/` 里「析构即释放」的语义（如 `ImageReader` 的 close fd）已改成**所有提前 return 路径显式 release**，
  新增末尾的 return 时别忘了补。
- 快照/注册表类对象故意**永不释放**（跨 fork 共享），改动时保留这个决定并保留注释里的理由。

**验证方式（不编译整个 APK 也能做）**：真实 NDK clang
`aarch64-linux-android26-clang -std=gnu11 -fsyntax-only -Wall -Wextra -D_GNU_SOURCE` 逐文件过，
再加 `-Wl,--no-undefined` 链接一次宿主库能抓出所有漏编的 `.c`（**这条最有用**：C 化后
`box_config_library_sets_*` 从 header-only 变 out-of-line，只有链接能发现）。

### 4.7 `link/`（native↔native 的注册与互调通道）

访客进程 ↔ service（`:black`）之间的**双向 native 调用通道**。一条传输层（socket）+ 一个可选数据面
（共享内存），**没有 binder**。

| 平面 | 实现 | 说明 |
|---|---|---|
| 控制面 | AF_UNIX `SOCK_SEQPACKET` **抽象命名空间**，地址 `\0blackbox.link.<uid>` | 地址只由 `getuid()` 推导，**不需要任何环境变量**；`SOCK_CLOEXEC`，exec 出去的子孙不会继承 |
| 数据面 | 每端一块共享内存环 + `SCM_RIGHTS` 传 fd（`link_shm.c`） | 载荷超过 `BOX_LINK_INLINE_LIMIT`=1024 才走它；建不起来只退回内联，不失败 |

**为什么不能有 binder**：native 侧要当服务端，第一个 `AIBinder*` 只能来自 `AIBinder_fromJavaBinder`
（要 ART）或 servicemanager 注册（要 `servicemanager:service_manager add` 权限，应用域没有）；binder 句柄
不能经 `SCM_RIGHTS` 传递；fork 继承的 `/dev/binder` 因 `binder_proc` 是 per-open 的也不可复用。而
`vmpreload` 会被加载进 vapp 的**所有**子进程，绝大多数没有 ART（`ProcessBuilder` 起的 `ls -la /` 就是）
→ 只有 socket 能做到全覆盖。这也是「配置不再沿 exec 链用环境变量传递」的落点。

**身份与配置由宿主解析**：服务端用 `SO_PEERCRED` 拿内核可信的 pid，回问 Java 侧注册的
`VpidResolver`（`LinkEncapsulation.resolveByVpid`）/ `ChildResolver`（`resolveChild`）/
`ClientResolver`（`resolveClient(pid)` → `BProcessManager.findProcessByPid`），拿不到再沿
`/proc/<pid>/stat` 的 ppid 链找已注册的虚拟进程祖先（`link_ancestry`）；`RemoteConfig` 由
`ConfigResolver`（`LinkEncapsulation.resolveConfig` → `BEnvironmentX` + `ProcessCore`）当场算。
客户端**不需要**任何 Java 侧代码，也不需要环境变量。

**协议（`link/link.h`：`#define BOX_LINK_PROTOCOL_VERSION 4`（`:42`）、`#define BOX_LINK_ROOT_PARENT_VPID (-1)`（`:45`）、`enum box_link_sock_code`（`:63` 起）、`enum box_link_result_code`**
> 旧 `link_protocol.h` / `link_wire.h` / `link_shm.h` / `link_socket.h` / `link_registry.h` /
> `link_hidden.h` / `link_client.h` **已全部并入 `link/link.h`**（本次重构）；嵌套类型名是
> `box_link_Wire`（含 `box_link_Wire::Writer` / `box_link_Wire::Reader`）、`box_link_Shm`、`box_link_Sock`。
- `BOX_LINK_SOCK_REPLY=0`（回复专用，方向由发起方决定，不是「客户端码/服务端码」）
- `BOX_LINK_SOCK_REGISTER=1`：in `i32 version, i32 vpid, i32 isChild`；out `i32 result, ClientInfo, i32 hasSets,
  RemoteConfig, [LibrarySets]`。`isChild=0` 报自己的 vpid，`isChild=1` 报**父进程**的 vpid，service 现分配。
- `BOX_LINK_SOCK_INVOKE=4`（双向调对方函数）、`BOX_LINK_SOCK_QUIT=5`（服务端下发的自杀）、`BOX_LINK_SOCK_SET_HIDDEN_LIBRARIES=6`、
  `BOX_LINK_SOCK_SET_CLIENT_CONFIG=7`、`BOX_LINK_SOCK_ATTACH_REGION=8`（`SCM_RIGHTS` 传共享内存 fd）、`BOX_LINK_SOCK_SET_LIBRARY_SETS=9`。
- 注册即隐含 keep-alive：**没有 unregister / pull-config 这类码**，连接断了就等于注销，配置总在注册回包里给全。

**`link_registry`**（`link/link_registry.c`）：`box_link_register_handler(functionId, handler)`（`:43`）/ `box_link_dispatch_handler`（`:58`），
`box_link_Handler = bool(*)(const uint8_t*, size_t, std::vector<uint8_t>*)`（`link/link.h:602`）。**dispatch 时不持锁调 handler**
（handler 内部再注册会自锁）。载荷超 `kMaxPayload=64KB` 回 `kErrTooLarge` 并回空数组，**不截断**。

**框架名单（`box_config_*`，`config/config.h` + `config/config.c`）**：四份表 —— `hidden`（短名）/ `self`
（so 全名）/ `shim`（so 全名）/ `directories`（目录子串），`kMaxLibraries=64` / `kMaxDirectories=16`。
> 旧 `config/framework_config.{h,cpp}` **已改名 `config/config.{h,cpp}`**；`hook/self_libraries.h` 已删，
> 判定统一走 `box_config_is_self_library()`。**权威来源是 Java 侧 `LinkEncapsulation`**，经注册回包与 `BOX_LINK_SOCK_SET_LIBRARY_SETS`
下发；native 侧只保留「service 还没连上」的编译期兜底 `kBootstrap*`。查询 `box_config_is_self_library` /
`box_config_is_hidden_library` / `box_config_is_owned_directory` / `box_config_is_shim_library` + 四个 `box_config_*_count()`/`box_config_*_at()`，**全部无锁、
无分配**（定长快照 + 一次 acquire 读；旧快照永不释放，vfork 子进程可能还在读）。`box_config_publish(&sets)`
是「整份填好再换指针」，`has_*` 标志区分「这一桶不动」与「显式清空」；`box_config_set_publish_listener`（`box_config_publish_listener_t` = `void (*)(void)`）给 PLT 后端
补 `bytehook_add_ignore`。改了名单却漏了标志 → 一次「只下发隐藏名单」会把 self/shim 表清空，PLT 腿立刻
给自己打补丁。

**`link_hidden`**（`link/link_hidden.c`）：把下发内容发布进 `Config`（`box_link_set_hidden_libraries` 调
`box_config_publish_hidden`，`box_link_set_library_sets` 调 `box_config_publish`，两者共用内部 `apply_published()`），
再接管 `hide/hide.h` 的两个挂点 —— `box_hide_set_maps_line_filter(maps_line_filter)`（maps/smaps 文本视图）
与 `box_hide_set_extra_disguise_matcher(extra_disguise_matcher)`（`dl_iterate_phdr` 枚举视图）。
检查 `box_hide_has_map_read_hook()`（没装上就 LOGW 并返回 0），再调 `box_hide_verify_map_view()` 自检，
**失败只 LOGE**（源码注释：「没有可以降级到的开关（hide 的行为在编译期固定）」）。
名单在注册回包里**就地带回并立刻应用**，不等后续推送。

**`link_shm`**（`link/link_shm.c`，`box_link_shm_*`）：每端 256KB 环形区（`BOX_LINK_SHM_REGION_CAPACITY`=256*1024，头 4KB = `BOX_LINK_SHM_REGION_HEADER_SIZE`，记录 = `u32 length` + 数据，可跨环尾
两段拷）。同步用 `__atomic_*` 的 acquire/release，**不用 `PTHREAD_PROCESS_SHARED` 互斥量**（SPSC 不需要锁，
bionic robust mutex 跨进程在低版本有坑）。fd 用 `syscall(__NR_memfd_create=279, MFD_CLOEXEC)`
（`memfd_create` 的 libc 包装是 API 30 才有，minSdk 23），失败退回 `/dev/ashmem`。

**构建（按工作范围分目录，service 侧不在 box-native）**
- `libvmpreload.so` 编 `Bcore/box-native/src/main/jni/link/` 的
  `link_registry.c` / `link_hidden.c` / `link_client.c` / `link_socket.c` / `link_shm.c`（`BOX_LINK_SOURCES` 5 个），
  **两端共用的头只有 `link/link.h` 一份**；
  `preload.c:74` 里 `box_preload_register_module("link", &box_link_preload_init, BOX_PRELOAD_PRIORITY_LINK)` —— link 是必须组件，`priority=0`
  排最前并阻塞等 clientconfig。
- `Bcore/src/main/jni/link/` 的 `link_service.*`（注册表/下发/反向调用）与 `link_ancestry.*`（祖先链归属，
  唯一调用方是 `link_service.c` 的 `resolve_client`）**只**编进宿主 `libbmlink.so`
  （`Bcore/src/main/jni/`，`Bcore/build.gradle` 有 `externalNativeBuild`），该库再从 box-native 取两端共用的
  `link_registry/link_socket/link_shm`。`bmlink` 的 `target_include_directories` **只挂两个根**：本模块 `jni/`
  （`"link/link_service.h"`）与 `box-native/.../jni/`（`"link/link.h"` / `"config/config.h"` / `"log.h"`）——
  **第三个根 `${BOX_NATIVE_JNI_DIR}/link` 已在本次重构中移除**（共用头只剩 `link/link.h`，按带目录名引用即可）。
  `bmlink` 与 `vmpreload` 编了同一份 `link_registry`，**`bmlink` 加 `-Wl,-Bsymbolic`**（`Bcore/src/main/jni/CMakeLists.txt`）防止同进程符号串味。

**硬规则（都是踩过的）**
1. ⚠️ **绝不能在 socket 连接的读线程里对同一条连接发同步请求**（例如 `BOX_LINK_SOCK_REGISTER` 里调 `push_*_to`）：
   回包没人读，必然等满 800ms 超时。配置/隐藏名单必须随注册回包一起返回。同理**客户端读线程必须在发注册
   请求之前启动**（`start_reader` 排在 `client_register` 前面），否则症状是
   `link-sock: request 1 to pid X timed out` 每 800ms 刷一次、无限重连。
2. ⚠️ **取锁顺序固定 `mutex → region_mutex`**，且任何会回调 Java 的函数（`config_for` / `resolve_client`）
   必须在**锁外**调用 —— 它内部会再取同一把 `mutex`，也会进 `BProcessManager` 自己的锁，持锁调用必自锁。
   `service_set_remote_config` 因此拆成「锁内抓快照 → 锁外算配置 → 锁内写回 → 锁外推送」四步。
3. ⚠️ **`Connection` 用引用计数（`refs`）而不是 `unique_ptr`**：读线程停在 `poll(conn->fd)` 上时另一线程
   删对象就是 UAF。`find_connection` 返回值**已 retain**，用完必须 `release_connection`。关闭走
   `close_connection`（会回调 `peer_gone`），不要直接 `close(fd)`。
4. ⚠️ **fork 出来的子进程必须重建全部客户端状态**：fork 只复制调用线程，连接线程在子进程里不存在，
   但 `ClientState::thread_started` 被原样继承 → 子进程再调 `client_start()` 直接 `return true` 永不建线程
   （症状：`ps` 里有该 pid，注册表里没有）。两层解法：① `pthread_atfork(nullptr, nullptr, on_fork_child)`
   换一份新 `ClientState`（拷 `seed`/`dispatch`/`on_registered`/`running`，`seed.pid = getpid()`，继承的 fd
   直接 `close()`，`forked = true` 让连接线程先 `usleep(150ms)` 等 fork+exec 走完）；② `client_state()` /
   `state()` 每次按 `getpid()` 惰性校验，pid 变了就重建。**两条都绝不能 lock 旧状态的互斥锁** —— 旧锁可能
   正被已消失的线程持有，一 lock 就永久卡死。
5. ⚠️ **`hooked_execve` 的 `inject_guest` 必须把「本进程是虚拟进程」也算进去**：vapp 由 zygote fork 出来，
   环境里没有 `LD_PRELOAD`（`libvmpreload.so` 靠 `System.loadLibrary` 的 `DT_NEEDED` 进入），它 exec 的
   `sh`/`logcat` 都在 `/system/bin` 下，只按路径判断会一律漏注入。正确判定：
   `program_is_guest || interpreter_is_guest || (redirect_snapshot() != nullptr && internal_prefix[0] != '\0')`。

**Java 入口**：service 侧 `xin.micro.blackbox.server.LinkNative`（`System.loadLibrary("bmlink")`，native
方法全 `n` 前缀；两个 `@Keep` 静态回调 `resolveClient(int)` / `resolveConfig(int,int,String)` 供 JNI 反调）
+ `LinkManager` + `BLinkManagerService`（AIDL `ILinkManager`，注册名
`ServicesNames.LINK_MANAGER = "link_manager"`，`BindProvider` 的 `VM` 方法可取到）。app 侧
`LinkProcessActivity`（主菜单「已注册进程」）通过 `LinkRepository` 查看/远程自杀。**访客侧没有任何 Java 代码**。

完整文档见 `docs/link.md`（架构图、协议表、身份解析三级、SPSC 环布局、生命周期、排查表、已知限制）。
改 link 之前先读它。

### 4.8 环境变量

**读 `BOX_*` 的 `getenv` 只剩两处**：`preload.c:106` 的 `box_preload_is_enabled()` 与
`link/link_client.c:418` 的 `resolve_vpid()`，读的都是同一个 `BOX_PRELOAD_VPID_ENV_NAME`
（`vm_vpid.h:20` 的 `BOX_VPID`）。`crc/crc_snapshot.c:408-409` 的 `kTmpDirCandidates[]`
（`TMPDIR`/`TMP`/`TEMP`/`HOME`/`EXTERNAL_STORAGE`）是标准临时目录探测，与框架配置无关。

| 变量 | 作用 | 默认 |
|---|---|---|
| `BOX_VPID` | **唯一的引导变量**：exec 时下发的是**父进程**的 vpid，既是 preload 总开关又是 link 注册的 `isChild` 键 —— service 收到后分配一个属于子进程自己的 vpid 并回下 clientconfig | 未设 = 非虚拟进程 |

**已彻底删除、源码里连过滤逻辑都不再有的历史变量**（不要再加回来，任何新配置都走 clientconfig）：
`BOX_VM_PRELOAD` / `BOX_VM_ALL_EXEC_MEM_SYSCALL_HOOK` / `BOX_VM_SYSCALL_INSTRUMENT_ALL` /
`BOX_VM_SYSCALL_SKIP_UNKNOWN_SITES` / `BOX_VM_SYSCALL_DUMP` / `BOX_VM_LOG_OPEN` /
`BOX_IO_INTERNAL_PREFIX` / `BOX_IO_EXTERNAL_PREFIX` / `BOX_IO_USER_ID` / `BOX_IO_HOST_PACKAGE` /
`BOX_IO_PATH_TRACE` / `BOX_IO_HOOKS_OFF` / `BOX_IO_GUEST` / `BOX_HIDE_PROFILE` / `BOX_HIDE_FEATURES` /
`BOX_HIDE_OFF` / `BOX_HIDE_ON` / `BOX_LINK_HIDDEN` / `BOX_LINK_IDENTITY` / `BOX_CRC_*` / `BOX_HOOK_DEBUG`。

注意 `BOX_*_SOURCES`（CMake 变量）与 `BOX_*_H`（include guard）不是环境变量。

### 4.9 本次重构不变量（2026-11 native 层 C 化重构；改代码前必读）

> 这一节记录**native 层当前形态的硬约束**。中间经历过一次 C++ 类化重构，随后又**全面 C 化**
> （§4.7a）。当前约束是 **C11 自由函数 + `box_<模块>_*` 前缀**，任何新代码都要符合，
> 否则会把「删掉 57 个 .cpp」那轮工作白做回去。范围是两个 jni 树
> （`Bcore/box-native/src/main/jni` 与 `Bcore/src/main/jni`）。

1. **没有 namespace，没有 class，没有 static 成员**。一切对外接口是
   `box_<模块>_<动词_宾语>()` 自由函数：`box_config_*` / `box_hook_*` / `box_util_*` / `box_io_*` /
   `box_exec_*` / `box_hide_*` / `box_syscall_*` / `box_crc_*` / `box_link_*` / `box_preload_*` /
   `box_lsplant_*`，宿主侧 `box_link_service_*` / `box_link_ancestry_*`。类型一律
   `box_<模块>_<名词>_t`（`box_link_client_info_t` / `box_hook_spec_t` / `box_hook_installer_t` /
   `box_hook_inline_outcome_t` / `box_link_shm_region_t`…），编译期常量是 `BOX_<模块>_<名>` 宏
   （`BOX_HOOK_INLINE_FRAMEWORK` / `BOX_HOOK_PLT_FRAMEWORK` / `BOX_LINK_INLINE_LIMIT`…），
   枚举值是 `BOX_<模块>_<组>_<值>`（`BOX_LINK_SOCK_REGISTER` / `BOX_HOOK_INLINE_DOBBY`…）。
   **不要新增 `namespace` / `struct` 内函数指针成员 / 带构造的全局对象**，也不要用
   Google C++ 风格的 `kFoo` / PascalCase 类型名 / camelCase 字段（§4.7a）。
2. **每个模块只有一个头**：`config/config.h`、`hook/hook.h`（+`hook/backends.h`）、`common/util.h`
   （+`common/syscall_util.h`）、`io/io.h`、`exec/exec.h`、`hide/hide.h`、`syscall/syscall.h`、`crc/crc.h`、
   `link/link.h`、`lsplant/lsplant-helper.h`（+`lsplant/lsplant-unhook-guard.h`）。
   **不要再拆 `<模块>_xxx.h`**；`.c` 全部平铺，**没有 `hook/dobby/`、`syscall/hooks/` 这类子目录**。
3. **没有运行期开关，只有编译期常量**。已删：`box_hide_set_map_hider_enabled(bool)`、
   `box_io_set_path_trace_enabled`、`box_syscall_set_all_executive_mem_syscall_hook` /
   `is_all_executive_mem_syscall_hook_enabled` / `set_exec_mem_hook_installer` / `ExecMemHookInstaller` /
   `box_vm_set_all_executive_mem_syscall_hook`、`box_crc_file_redirect_enabled()`、hide 的 7 位掩码与
   `set_hide_features` / `normalize()`。替代物：`BOX_HOOK_INLINE_FRAMEWORK` / `BOX_HOOK_PLT_FRAMEWORK` /
   `BOX_HOOK_PLT_SCOPE_ALL`、`BOX_SYSCALL_ALL_EXECUTIVE_MEM_SYSCALL_HOOK = true`。
   **例外且唯一**：`box_preload_is_enabled()` —— 它是 `BOX_VPID` 的 env 门，不是 toggle。
4. **零 lambda / 零 `std::function` / 零变参模板 / 零 `std::unique_ptr`**（两个 jni 树内）。
   3 处 `unique_ptr` 改裸指针 + 显式 delete：`hide/map_hider.c` 的 streams 表、
   `lsplant/lsplant-helper.cpp` 的 `ElfImage *g_cache_image`、`link/link_socket.c` 的 `std::vector<Peer *>`。
   回调一律走函数指针 + `void *context`。`box_preload_register_module` 的 `InitCallback` 是 `void (*)()`，
   **不接受 lambda**；`box_config_publish_listener_t`、`box_io_*` 的五个 filter typedef、`box_hide_*` 的
   `box_hide_maps_line_filter_t` / `box_hide_read_sink_t` / `box_hide_fd_close_sink_t` /
   `box_hide_extra_disguise_matcher_t` 同理。
5. **`box_hook_slot_t` 是 `struct { _Atomic(void *) fn; }`，不是模板也不是 class**。旧的
   `template <typename Fn> class HookSlot` 已删除；改为
   `box_hook_slot_get(box_hook_slot_t *)` / `box_hook_slot_get2(box_hook_slot_t *, box_hook_slot_t *)` /
   `box_hook_slot_publish(box_hook_slot_t *, void *)` / `box_hook_slot_available(box_hook_slot_t *)` /
   `box_hook_publish_to_slot(dobby_dummy_func_t, void *)`。静态初始化用 `BOX_HOOK_SLOT_INIT`。
   `io/hook_call.h` 的 `pick_original` / 变参 `dispatch` 也删了 —— 每个 `hooked_*` 自己写
   **三行**：`box_hook_slot_get(g_xxx)`（别名用 `slot_get2`）→ null 检查 → 裸 `sys_xxx` 兜底（~84 处调用点）。
6. **`box_syscall_for_each_maps_entry` 只收函数指针 + context**：
   `typedef bool (*box_syscall_maps_visitor_t)(const box_syscall_maps_entry_t *entry, void *context);`
   `bool box_syscall_for_each_maps_entry(box_syscall_maps_visitor_t visit, void *context);`。
   原来 11 处 lambda 调用点全部改成「命名 static visitor + context 结构体」。别再引入 `std::function`。
7. **`box_hide_verify_map_view()` 自动跑**：`box_hide_install_map_hider()` 装完
   read/close/lseek 三个 hook 后自己调一次内部 `verify_map_view_impl()`，失败只 LOGE。
   外部调用点只剩 `link/link_hidden.c:78`（发布新名单后），且**失败也只 LOGE** ——
   没有可降级的开关。**不存在 `box_hide_set_map_hider_enabled(false)` 这条路**。
8. **C 化杂项**：`std::string_view` 从 25 处降到 3 处，**全部在 `lsplant/lsplant-helper.cpp`**（它们是
   lsplant AAR 头里固定的 `lsplant::InitInfo` resolver 签名，改不了）—— 其余一律用模块内
   `struct Slice { const char *data; size_t size; }`。lsplant unhook guard 的 `std::unordered_map` 改成
   malloc/realloc 数组 + 线性扫；`crc` 的 `std::thread` 改 `pthread_create(PTHREAD_CREATE_DETACHED)`；
   `std::condition_variable` 谓词改 deadline `while` 循环；`preload.c` 的 `std::stable_sort` 改
   **手写插入排序**；`std::sort` 比较器改具名函数（`crc_image.c:679-688` 的区间插入排序同理）。
   `prefix.h` 去掉了 `<string_view>` / `<ctime>`；`log.h` 的 guard 是 `BOX_LOG_H`。
9. **改了行为的地方**：`hide` 的 maps VMA 合并、内存换匿名页（`memory_hider`）、跨进程过滤
   **永久删除**；`io` 的 path tracing **整个特性删除**；`VMCore` 的两个 hide JNI 删除，
   `vmcore.c` 从 **4 个 native** 增至 7 个（2026-12 加了 binder 拦截的 3 个）；`exec/` 从 `io/` 独立出来
   （`io/io.h` 仍声明 `box_io_hooked_execve` / `box_io_prepare_exec_hook`，实现搬到 `exec/hooks_exec.c`）。

### 4.10 `binder/`（native 拦 `IPCThreadState::transact`，取代 reflect.Proxy，`0.9.35-W` 起）

**动机**：见 §3.3 与 §5.1。`BinderInvocationStub` 把 `java.lang.reflect.Proxy` 塞进
`ServiceManager.sCache`，一旦有 native 代码通过 JNI 回调那个 proxy，CheckJNI 因 proxy 的
`GetDexCache()` 与接口方法 `dex_method_index` 不同源而 abort，Java 层无解。

**做法**：`IPCThreadState::transact` 在 `BpBinder::transact` 之下、`writeTransactionData` 之上，
`data`/`reply` 都是完整 `Parcel`，请求还没进驱动 —— 在这里就地写好 reply 并返回 `NO_ERROR`，
对调用方与「真的往返了一趟内核」完全等价，因此**不需要回答「谁是真正的 IBinder」**，也就不需要
proxy、不需要改 `sCache`。一次拦截同时覆盖同步与 oneway（oneway 只是 `flags` 带 `TF_ONE_WAY`）。

**关键事实（改它之前必读）**：

1. **只编进 `libvmcore.so`**。`binder_java.c` 直接 `#include <jni.h>`，而 `libvmpreload.so` 会被
   `LD_PRELOAD` 进没有 ART 的 fork 子进程 —— 所以 `binder/` **刻意不在 `CMakeLists.txt` 的
   `VM_C_SOURCE_DIRS` 里**（那一组全部编进 vmpreload），单独 GLOB 后只挂 `vmcore`。
   `hook/` 与 `common/` 的符号由 vmcore 通过 `DT_NEEDED → libvmpreload.so` 拿到，不重复编译。
2. **符号名**：`_ZN7android14IPCThreadState8transactEijRKNS_6ParcelEPS1_j`，在
   `frameworks/native/libs/binder/libbinder.arm64.map` 的 version script 里，Android 8→16 逐版本核对未变。
   走 `box_xdl_open("libbinder.so", XDL_DEFAULT)` + `box_xdl_sym_export`（不需要 `.symtab` 兜底）。
3. **必须 `force_inline = true`**：`transact` 的调用点遍布 libbinder 自己与每个直接持有
   `IPCThreadState` 的库，PLT/GOT 腿只改「调用者自己的」GOT 槽，覆盖不到。
4. **事务头（`Parcel::writeInterfaceToken`，非 RPC）**：`int32 strictModePolicy | int32
   callingWorkSourceUid | int32 kHeader` + `String16 描述符`。`kHeader` 是
   `B_PACK_CHARS('S','Y','S','T')`（系统）或 `'V','N','D','R'`（`__ANDROID_VNDK__`）。
   String16 = `int32 len` + `char16_t[len]` + `' '` + 补齐到 4 字节。**用纯字节解析，绝不能用
   `Parcel::readInt32`/`readString16`** —— 那些会推进 `mDataPos`，而 `writeTransactionData` 送出的
   长度是 `ipcDataSize() == max(mDataSize, mDataPos)`，指针被挪过就送错长度。
5. **空 Parcel 必须直通**：`BpBinder::getInterfaceDescriptor()` 的 `INTERFACE_TRANSACTION` 就是
   `data() == NULL`。`hooked_transact` 第一条分支专门挡这个，没有它第一次解引用就段错误。
6. **Parcel 是 C++ 类，成员私有**，只能用导出的访问器：`_ZNK7android6Parcel4dataEv` /
   `8dataSizeEv` / `12dataPositionEv` / `15setDataPositionEm`（都是 const 成员，注意 `_ZNK` 前缀）。
   注意 `setDataPosition` 还会清 `mNextObjectHint`/`mObjectsSorted`，越少调越好。
7. **Java 侧必须复用真实 `Parcel*`**，用 `Parcel.obtain(long nativePtr)`（`@hide` protected static，
   JNI `GetStaticMethodID` 不看修饰符，但非 SDK 限制要靠 `BlackBoxCore.doAttachBaseContext()` 的
   `HiddenApiBypass.addHiddenApiExemptions("")` 先解除）。包装出的对象 `mOwnsNativeParcelObject
   == false`，`recycle()` 只回 `sHolderPool`，不会销毁我们的 Parcel。
   **不能改成「复制字节 + unmarshall」**：`android_os_Parcel_unmarshall` 只 memcpy 数据、**不重建
   object 表**，带 binder 参数的事务读出来就是 null；而 `marshall()` 本身在 `objectsCount() != 0`
   时直接抛异常。
8. **同接口重入闸门**（`_Thread_local` 活动描述符栈，深度上限 8）：Java hook 可能为了拿真实值再取
   同一个服务调同名方法，那个调用会重新走到 replacement，不加闸门就无限递归。
9. **槽未就位时 `forward()` 返回 `UNKNOWN_TRANSACTION`（`-EBADMSG`）而不是调空指针**：安装窗口内
   别的线程可能已在跑新入口而 trampoline 尚未发布。
10. **能力边界（决定了哪些接口能迁、以及怎么写）**：两条约束，别搞混 ——
    - **不能改写被转发的事务**：未认领时 `forward()` 送出的是调用方的原始 `Parcel`，Java 侧
      `dispatch` 拿到的 `Object[]` 只是解码副本，改它**不影响**转发。要「带改写后的参数再问一次」
      必须由 hook 自己调真实服务。
    - **但「先取真实结果再加工」是可以做到的**：靠第 8 条的重入闸门 —— 同一描述符已在本线程处理中时，
      嵌套 `transact` 直通系统服务。所以 hook 在 `beforeHook` 里就能拿到真实结果并合并，**不需要
      afterHook**。`proxies/pm/PackageManagerStub` 的列表类 hook（`getInstalledPackages` /
      `getAllPackages` / `queryIntent*`）与 `ReplaceFirstPkgHook` 全是这么写的。
    - 仍只对已 attach 到 ART 的线程生效，纯 native 线程一律直通。
11. **新增被拦接口不用改 native**：只在 `client/hook/binder/NativeBinderInterceptors` 里
    加一行 `XxxStub.register()`（内部 `NativeBinderRegistry.register(...)`），描述符必须与 AIDL 的
    `DESCRIPTOR` 逐字一致。**表容量 128 两侧同构**（`binder_registry.h` 的
    `BOX_BINDER_MAX_INTERFACES` 与 `NativeBinderRegistry.INTERFACES`），满了会在两侧分别打日志。
    `NativeBinderInterceptor.onTransact` 的**名字 / 参数顺序 / 签名**被 native 的 methodID 缓存硬编码，
    `gradle/consumer-rules.pro` 已加 keep。
12. **`HookManager.init()` 第一行就是 `NativeBinderInterceptors.install()`**，并在其中逐个调
    62 个服务 `XxxStub.register()`；装不上只 `Log.w` 并让这些接口在本进程无 hook，绝不中断启动。
    每组的 `register()` 内部各自 `try/catch(Throwable)`，`safely(...)` 再包一层。
13. **全量迁完（2026-12）**：登记数 = 62 个 `XxxStub.register()` + `IDeviceIdentifiersPolicyService`
    + `PackageManagerStub`。**`IPackageManager` 的迁移是最早的范本**：`client/hook/proxies/pm/PackageManagerStub` 登记
    `"android.content.pm.IPackageManager"`，约 64 个方法（截断 / 改写 / 枚举合并 / 签名四族）。
    **类名收敛**：删掉旧的 `PackageManagerStub`（`@Deprecated` 空壳），把原 `LitePackageManagerStub`
    的实现迁到 `proxies/pm/PackageManagerStub`（全项目只留这一个 PM 实现）。随之删除
    `BinderInvocationStubX`（其唯一用户是原 `LitePackageManagerStub`）、`base/ReplaceBinderHooks`、
    `base/ResultBinderHook`。注入链整段消失：不再改 `ActivityThread.sPackageManager` /
    `ContextImpl.mPackageManager` / `ApplicationPackageManager#mPM` / `ServiceManager.sCache`。
    - **`BinderMethodHook` 只给 `Object[]`、不给 `Method`**：需要方法名（ask-real）或需要
      `returnsNullResult()` 按参数判定的 hook，**一个实例只能挂一个方法名**，状态用 `ThreadLocal`
      （`dispatch` 里 `beforeHook` 与 `returnsNullResult()` 同线程紧邻调用），用完即 `remove()` ——
      binder 线程池复用，残留会跨请求存活。
    - **有数据依赖的 hook 不能在注册期构造**：`ParceledListSliceCompat.create()` 在构造器解析不到的
      老 ROM 上抛 NPE，注册期调用会把整张表带走。`EmptySliceForVirtualHook` 为此每次调用现造
      （失败则返回 null 放行）。
    - **`IPackageManager` 在 AOSP 16 有 203 个方法且无重载**，所以 `NativeBinderRegistry` 的
      「同名取参数最少者」降级策略在读参数上安全；改 PM hook 时仍应先核对 AIDL 里 flags / userId
      的下标（`getInstalledPackages` 的 flags 在 0，`resolveIntent` 的在 2，`queryIntent*` 的
      userId 在 3）。
    - **`SearchManagerStub.realComponentExists` 语义已改**：它以前用「注入前抓到的原始 PM 快照」判
      「真实 PMS 不认识这个组件」，而 PM 迁走后那次嵌套 `getActivityInfo` 会被 `ComponentInfoHook`
      接住并返回虚拟组件，答案会反。现在先用 `BPackageManager.isInstalled` 判虚拟包并直接返回
      false，再去问真实 PMS。**别把它改回快照式判断。**
    - `mirror.android.content.pm.IPackageManager`（新增）提供 `TYPE` 与 `Stub.asInterface`；
      后者就是 ask-real 用的入口。

14. **`out` / `inout` 参数**：AIDL 的 `out` 参数**不在 data 里**（Stub 侧 `new Xxx()` 造空对象；
    out 数组多一个长度 int），按「全部 in」去读必然错位、末尾校验失败整条 hook 静默失效。给
    `NativeBinderRegistry.Interface` 传第 4 个参数 `outParams`（`Map<String,int[]>`，方向用
    `AidlParcelCodec.DIR_IN/DIR_OUT/DIR_INOUT`），**只有带 out 参数的方法才需要登记**。`writeResult`
    先写返回值再按方向依次写 out 参数；写 Parcelable / Parcelable[] / List<Parcelable> 一律带
    `PARCELABLE_WRITE_RETURN_VALUE`（`InputChannel`/`SurfaceControl` 靠它 `dispose()`）。
15. **`AttributionSource` 参数**：`AidlParcelCodec` 走 `AttributionSourceState.CREATOR` +
    `AttributionSource(state)` 构造器，绕过 `AttributionSource(Parcel)` 里的 `enforceCallingUidAndPid()`
    （本地解码时 `isDirectlyHandlingTransaction()` 不成立，直接解必抛 SecurityException）。
16. **`void` 方法 + 截断型 hook 必须 `returnsNullResult()==true`**：`dispatch` 的判据是「`beforeHook`
    返回 null 且 `!returnsNullResult()` → 不认领、原样转发」。ask-real 型 hook 即使返回类型非 void、
    真实结果恰好是 null 也必须 `returnsNullResult()==true`（用 `ThreadLocal` 记录「本次已代问」），
    否则改写白做、原始参数被转发。
17. **ask-real（`hook/binder/NativeCalls`）**：native 未认领时转发的是调用方原始 Parcel，改 `args`
    不影响转发 → 要带改写后的参数生效，hook 必须自己 `NativeCalls.call(service, method, args...)`
    再问一次真实服务（靠第 8 条重入闸门不递归）。`NativeCalls.interfaceOf(descriptor)` 用
    `Class.forName` 解析 @hide 接口，不需要为每个接口写 mirror。
18. **方向表长度对不上必须放弃解码，不能退化成「全部 IN」**（`AidlParcelCodec.decodeArgs`）：
    OUT 参数被当 IN 读时，`Parcel` 越界读返回 0 且**不推进指针**，「读完到 dataSize」的校验会被
    误判成功，dispatch 拿到一组 null 的 out 对象。ask-real 型 hook 带着它代问真实服务会**先真的
    执行一次**（例如 addToDisplayAsUser 加了窗口），失败后再返回 null 退回 native 转发原始事务
    → 第二次命中 `ADD_DUPLICATE_ADD`，访客崩在 `BadTokenException: window ... has already been
    added`（Android 16 QPR2 真实踩过，见 §5.1A）。decodeArgs 现在：方向表长度 != 实际参数个数 →
    直接返回 null（整条转发）；每个参数解码后检查指针推进量（非数组 OUT 必须不推进，其余必须
    至少推进 4 字节）。
19. **`IWindowSession` 不能按某一版本写死 out 方向表**（`proxies/vm/WindowSessionStub`）：
    AIDL 签名随 Android 版本一直改。`addHook()` 反射取 `IWindowSession.getMethod(name)` 的
    `getParameterTypes()` 按「参数个数（+ relayout 10 参时看 WindowRelayoutResult 在倒数第二
    还是最后）」选表，对不上的方法**不登记**（少一个 hook 可以接受）。各版本布局：
    addToDisplay* 12/13 = 5~6 IN + 3 OUT、14~16 = 5~6 IN + 5 OUT、16 QPR1+ = 5~6 IN + 2 OUT、
    17 QPR2 = 全 IN（返回 AddWindowResult）；relayout 12/13/14 = ...、15/16 = 8 IN + 1 OUT、
    16 QPR1+ = 8 IN + 2 OUT、17 = 9 IN + 1 OUT；grantInputChannel 12=7+1、13=9+1、14~16=11+1、
    16 QPR2=11 IN（返回 InputChannel）、17=`WindowInputChannelParams` 单参。
20. **ask-real 失败绝不能返回 null**（`WindowSessionStub.WindowParamsHook`）：返回 null 在
    dispatch 里等价于「不拦截、转发原始事务」，而真实事务已经执行过 —— 对 addToDisplay* 就是
    重复加窗。失败要 `throw`，由 dispatch 按 AIDL 约定把异常写进 reply 结束事务（不再重发）。
21. **注册期（`register()`）不能读 `BClient` 身份**：`HookManager.init()` 跑在 `clientConfig`
    下发之前，`BClient.getVPackageName()` 那时是 null（`DevicePolicyManagerStub` 的
    `new ComponentName(null, "")` 曾在这里直接 NPE，整个 device_policy 的 hook 一个都没登记上）。
    固定返回值要用「每次 `beforeHook` 现取」的 Hook 子类（`VirtualPackageComponentHook` /
    `VirtualPackageNameHook`），不能把值在注册期算好塞进 `ConstantHook`。
22. **返回值的「交付形态」要按接口实际签名判定，不能按版本写死**（`ShortcutManagerStub`）：
    AIDL 返回值在版本间来回改。`IShortcutService` 的 `getShortcuts`/`getShareTargets`：8~11 与
    13~17 返回 `ParceledListSlice`，**只有 12** 返回 `AndroidFuture`；`requestPinShortcut`/
    `createShortcutResultIntent`：8~11 与 16+ 直接返回 boolean/Intent，12 返回 `AndroidFuture`，
    **13~15 是 void + 末参 `in AndroidFuture<T> ret`**。`ShortcutManagerStub.ShortcutHook` 用
    `modeOf(Method)` 反射签名分三种交付：DIRECT / FUTURE_RETURN（`completedFuture`）/ FUTURE_PARAM
    （调末参 future 的 `complete(value)`，返回 void；泛型实参是 String 时先把值转 String，否则
    13~15 的 `Boolean.parseBoolean(getFutureOrThrow(ret))` 会 checkcast 崩）。**一律 `futureOf()`
    在 16 上会把 `AndroidFuture` 按 `ParceledListSlice` 写进 reply**：客户端把 future 的 done/failed
    标志当成列表长度与类名读，`readParcelableCreator` 返回 null，崩在
    `BaseParceledListSlice.readCreator`（见 §5.1B）。
23. **codec 写 reply 前必须校验运行时类型与声明类型兼容**（`AidlParcelCodec.writeParcelable` /
    `writeOutArg`）：客户端是按方法声明的 CREATOR 去解 Parcelable 的，类型不符就是读坏数据
    （轻则 null、重则 NPE）。不符时抛 `IllegalArgumentException`，由 dispatch 把异常写回；
    **绝不能静默写一个「差不多」的对象**。
24. **hook 已经执行过之后，写 reply 失败不能退回转发**（`NativeBinderRegistry.Interface.dispatch`）：
    转发原始事务 = 重复执行一次（ask-real 的副作用已发生）。写 reply / 写异常失败一律
    `return HANDLED`（先 `reply.setDataSize(0); setDataPosition(0)` 清掉半截内容再写异常），
    这条事务就此结束。

25. **按名字反射找接口方法不能用 `interfaceClass.getMethod(name)`**：它其实是
    `getMethod(String, Class<?>...)`，省略变参等于「**零参数**方法」。AIDL 方法几乎都带参数 →
    必然 `NoSuchMethodException`，于是 hook 静默不登记（`ShortcutManagerStub` / `WindowSessionStub`
    都踩过：`ShortcutHook` 的 `modeOf` 全落到 DIRECT、`WindowSessionStub.addHook` 全部 return）。
    正确写法是遍历 `interfaceClass.getMethods()` 按名字匹配（`findMethod(Class, String)`），
    或者把参数类型写全。只在确实要零参方法时才可以用单参 `getMethod`。

26. **公共 hook 实现与 ask-real 包装**：服务 stub 不要各写一份 —— 固定返回值用
    `hook/proxies/ConstantHook`；改包名后 ask-real 用 `ReplaceLastPkgHook` / `ReplaceCallingPkgHook` /
    `ReplaceFirstPkgHook` / `ReplacePkgHook`（`FIRST`/`LAST` + ThreadLocal 截断语义）；按名找接口方法
    一律 `HookUtils.findMethod(type, name)`；`HookUtils` 还提供 `isVirtualPackage` /
    `firstComponent` / `lastString` / `resolveDescriptor`。`NativeCalls.callUnchecked(...)` 是
    `beforeHook` 里直接 ask-real 的写法（等价于旧 `try/catch(RuntimeException/Error/Throwable)` 模板）。
    注意：`ActivityManagerStub` / `AutofillManagerStub` / `UsageStatsManagerStub` /
    `WifiManagerStub` / `TelephonyRegistryStub` 里的同名内部类语义不同（`ActivityHook`/额外参数），不是重复。
    清理后 `client` 包 133 个 `.java`（新增 6 个共享文件、删 `arthook/Loader.java`），无未用 import、无同体重复类。


**排查**：`NativeBinderInterceptor.dumpStats()` 打 `{transacts, parsed, matched, intercepted}`。
`transacts` 不涨 = hook 没装上；`parsed < transacts` = 多数事务不是 AIDL 信封（正常）；
`matched < parsed` = 描述符没登记上；`intercepted < matched` = Java 侧没认领（code 不认识 /
`decodeArgs` 变体对不上 / `hook.isEnable()` 为 false）。

## 5. 已知风险 / TODO

### 5.1 legacy binder 代理（**全量迁移完成，旧路线已删除**）
历史：`ActivityTaskManagerStub` 曾继承 `BinderInvocationStub`（`queryLocalInterface()` 返回 reflect.Proxy，
被 native 调用会触发 §3.3 的 CheckJNI abort），后来改为 `ClassInvocationStub` + `InvocationBridgeBinder`。
**2026-12 起整条 dynamic proxy 路线被 native binder 拦截取代并删除**：

- `hook/proxies/` 下 **62 个服务 stub** 全部改成 `public final class XxxStub { public static void register() }`，
  统一由 `hook/binder/NativeBinderInterceptors.install()` 登记 `NativeBinderRegistry.Interface`。
- 删除：`BinderInvocationStub`、`ClassInvocationStub`、`InvocationBridgeBinder`、`MethodHook`、`BinderProxy`、
  `hook/base/**`、`proxies/libcore/OsStub`、`proxies/vm/WindowManagerStub`、
  `proxies/context/providers/VContentProvider`、`hook/delegate/ServiceConnectionDelegate`、
  mirror `IServiceConnectionBaklava`/`IServiceConnectionO`、`PluginEvent.ON_PREPARE_PROXY`。
- `HookManager` 只保留 6 个非 binder 注入器：`HCallbackStub` / `AppInstrumentation` / `PermissionCacheCompat` /
  `LockSettingsStub` / `SystemUpdateStub` / `WifiScannerStub`（后三个是「服务不存在时往 sCache 塞真实 Binder
  子类」的兜底 —— 描述符拦截做不到「没有服务时伪造服务」）。
- **`ServiceConnectionStubX`** 现在是 `IServiceConnection.Stub` 的真实子类（不是 Proxy）：
  `onTransact` 自解各版本 `connected` 布局（2/3/4 参数），回调访客真实连接时按参数个数反射挑重载。
- **`ContentProviderStub` / `SettingsProviderStub`** 变成静态工具：`wrap(IInterface, String)` 返回真实
  Binder 外壳（`ProviderCallBridge`），`ContentProviderNative.asInterface` 包出真实 `ContentProviderProxy`；
  去重判定 `ContentProviderStub.isWrapped(IInterface)`（原来 `instanceof Proxy`）。
- **`AttributionSource` 参数**由 `AidlParcelCodec` 解：走 `AttributionSourceState.CREATOR` +
  `AttributionSource(state)` 构造器，绕过 `enforceCallingUidAndPid`。
- **`out`/`inout` 参数**必须给 `Interface` 传 `outParams` 方向表（`AidlParcelCodec.DIR_OUT/DIR_INOUT`），
  否则解码错位整条 hook 静默失效。已知带 out 的：`IWallpaperManager` 三个方法、`ILocationManager.sendExtraCommand`、
  `IWindowSession`（addToDisplay* / relayout / grantInputChannel）、`IWindowManager`（6 个）、
  `IActivityManager`（getMemoryInfo / getMyMemoryState）。
- 容量：native `BOX_BINDER_MAX_INTERFACES` 与 Java `NativeBinderRegistry.INTERFACES` 都是 **128**（两侧同构，必须同改）。

能力边界（§4.10 第 10 条）：只能做**截断型**或**ask-real 型** hook（后者靠重入闸门直通真实服务，见 `NativeCalls`），
且只对已 attach 到 ART 的线程生效。详见 §4.10 与 `docs/struct/30-native/10-binder-interception.md`。

### 5.1A `BadTokenException: window ... has already been added`（Android 16 QPR2，0.10.0 踩过）
现象：访客冷启动即崩在 `ViewRootImpl.setView`（QPR2 行号 1699 附近）→ `WindowManagerGlobal.addView`
→ `ActivityThread.handleResumeActivity`，栈顶是 `WindowManager.BadTokenException: Unable to add
window -- window ... has already been added`，说明 `addToDisplayAsUser` 被**执行了两次**。
根因链（全在 `WindowSessionStub` + `AidlParcelCodec`）：
1. QPR2 的 `IWindowSession.addToDisplayAsUser` 是 6 IN + 2 OUT（out InputChannel +
   WindowRelayoutResult），而 `WindowSessionStub` 的方向表按 14~16 的 11 参写死；
2. 长度不符 → `AidlParcelCodec` 静默退化成「全部 IN」→ 末尾两个 out 被当 in 读，越界读
   返回 0 且不推进指针，`dataPosition() == dataSize()` 误判成功，args 里 out 是 null；
3. `WindowParamsHook` 拿 null 的 out 对象调 `NativeCalls.callOn`：真实事务发出，窗口已加；
4. `$Stub$Proxy` 回填 out 参数时对 null 调 `readFromParcel` 抛 NPE；hook catch 后返回 null
   → dispatch 判「不拦截」→ native 转发原始事务 → 第二次 `addToDisplayAsUser` →
   `mWindowMap.containsKey(client)` → `ADD_DUPLICATE_ADD`。
修复：见 §4.10 第 18、19、20 条（decodeArgs 严格拒绝长度不符 + 指针推进校验；
WindowSessionStub 按平台反射签名选方向表；ask-real 失败改为抛异常而不是返回 null）。

### 5.1B `BaseParceledListSlice.readCreator` NPE（Android 16 QPR2，访客初始化快捷方式时崩）
现象：访客进程（`initialize-shortcuts` 线程，GMS games 调 `ShortcutManager.getDynamicShortcuts()`）
崩在 `BaseParceledListSlice.readCreator:138` 的 `creator.createFromParcel` —— `creator` 是 null；
上游是 `IShortcutService$Stub$Proxy.getShortcuts` → `readTypedObject` → `ParceledListSlice$1`。
根因：`ShortcutManagerStub` 不管方法签名，虚拟包一律返回 `futureOf(...)`（`AndroidFuture`）。
16 上 `getShortcuts` 声明返回 `ParceledListSlice`，codec 按声明类型把 `AndroidFuture` 写进 reply
（`writeToParcel` 写 done/failed 两个 boolean），客户端按 `ParceledListSlice` 解：done=1 被当成
列表长度 1，failed=0 被当成元素类名（`readString16` 读到 null）→ `readParcelableCreator` 返回
null → NPE。修复：见 §4.10 第 22~24 条（按签名分 DIRECT/FUTURE_RETURN/FUTURE_PARAM；
codec 校验运行时类型与声明类型兼容；hook 执行后写 reply 失败不退回转发）。

### 5.2 独立原生崩溃（与框架 hook 无直接关系，需符号）
- `cn.kuwo.player:service` 的 `libp2p.so` SIGABRT（TP2P native），无 Java 帧。
- `com.eltavine.duckdetector`（DuckDetector）的 `libduckdetector.so` SIGILL（`ILL_ILLOPC`，`x17 == pc`，
  base+0x9e870），栈顶是它自己的 TEE 完整性校验路径。最可能是 syscall 模块改写它的 svc 指令被完整性哈希
  发现。⚠️ **二分前先注意 crc 模块早就是关的**（`preload.c:91` 注释），只剩一个嫌疑：
  `register_module("syscall", ...)` 那一行。手法：注掉它，再注掉 `hide`。

- `com.calvin.sigcheck`（Android 12 LineageOS GSI）SIGSEGV `SEGV_MAPERR fault addr 0x71 (read)`，
  落在 `libsigcheck.so+0x267cc`，由 `MainActivity.onCreate+870` 的 JNI 调用进入。
  **已定位：访客自己的 `checkMemDex` 把 `mInternalCookie[0]` 当 `DexFile*` 解引用。**
  该应用从 `DexFile.mInternalCookie` 取 `long[]` 后从下标 0 拉链；Android 11+ 的 cookie 布局是
  `[OatFile*, DexFile*, ...]`（`kOatFileIndex=0` / `kDexFileIndexStart=1`）。本次日志里
  `/data/app/~~.../oat/arm64/base.odex`（r--p）与 `base.vdex`（rw-p）被 ART 映射，说明实际用的是
  `OatFileBackedByVdex`（`location_` = 101 字符的 `base.vdex` 路径）。`OatFile` 布局：vptr@0、
  `location_`（std::string）@8；libc++ 非 alternate 布局下它的首 8 字节是 `cap/is_long` 位域：
  路径长 101 → capacity 104 → `(104/2)<<1|1` = **0x69**。应用把 0x69 当 `DexHeader*`，读
  `checksum`（+8）→ **fault addr 0x71**（对应寄存器 `x8=0x69`）。
  先前把它归为「独立原生崩溃」是错的；根因是 0.9.7 加的
  `/data/app/~~*/oat` 放行（见 §4.3.1）让该应用在虚拟环境里也拿到了 `OatFile*` 下标（放行前
  cookie[0] = 0，循环从 0 开始也不会崩）。修复：`is_real_oat_path` 已回退（见 §4.3.1 回退说明）。
  该 demo 在真机上若也有 base.vdex/base.odex 同样会触发这个自身 bug；`is_real_oat_path` 的回退保证虚拟环境不再额外制造这个触发条件（与旧版虚拟环境行为一致）。
  同日志里的 `AidlParcelCodec: cannot decode args of notifyDexLoad / enqueueTextToast` 是另一个
  与本崩溃无关的真 bug，已按 §3.4 修复。

### 5.3 `InstallResult` 的 `duplicate` / `conflict` 已删除（曾是从未实现的字段）
0.8.11(`cad1ab5`) 给 `InstallResult` 加了 `duplicate`/`conflict`/`published`，注释声称 `g_install_records`
负责 `(symbol, callee)` 去重 —— 但那个表**从未存在过**，两字段从未被写为 true（`published`/`plt_patched`/
`plt_registered`/`inline_installed` 也没有消费者）。现已连同 `InstallResult` 整个结构一起删除，
`box_hook_install()` 返回 `box_hook_inline_outcome_t`（`BOX_HOOK_INLINE_FAILED`/`_INSTALLED`/`_ALREADY_HOOKED`/`_HOOKED_BY_OTHER`）。
现状：重复安装同一 `(symbol, callee)` 不去重，会再登记一条 ByteHook 任务（不改 GOT，只在回调报
`GOT_VERIFY` 失败）。当前 io 表无重复项、无业务依赖，**别以为去重已生效**：要加依赖时得自己保证表里不重复。

### 5.4 libanort.so 的 LRT permission fault（未闭环）
guest `com.ChillyRoom.DungeonShooter` 启动约 0.3s 后 SIGSEGV：`esr 0x9200004f`（页已映射但不可写）、
`fault addr 0x7623xxxxxx`（**匿名 mmap 区**，不是 malloc 区），栈为
`art::jni::SmallLrtAllocator::Allocate + LocalReferenceTable::Initialize + Thread::Init +
Runtime::AttachCurrentThread` ← `libanort.so` 自建线程 Attach JNI。调用者落在**匿名可执行映射**
（自解密/加壳迹象）。
已排除：①「等 `is_library_linked` 再 patch 就安全」（真机回归崩得一模一样，时序 216ms→210ms）；
②插件目录误扫描（已由 `is_framework_owned_directory` 修掉刷屏）。已修的确定性缺陷：Dobby 并发补丁未
串行化、maps 走 stdio 踩 hide 的 fd 记账表。剩余嫌疑：`libc mprotect` 被 Dobby inline hook（默认已关闭）、
-1 站点的补丁。排查手段：取 tombstone 的 `/proc/self/maps` 与 `libanort.so` 的 ELF 段表对照，确认
`0x7623xxxxxx` 那段匿名 r-xp 是不是它的自解密区。**根治需要 stop-the-world 或 seccomp 级协调**，不在当前
范围。

### 5.4a com.ChillyRoom.DungeonShooter 的无声闪退（12-16 17:56，未闭环）

- 现象：`Mod_Menu` / `MoodToolsRoot: Root Activity attach probe window ended` 之后进程直接消失；
  main/system 日志里没有 Java 异常也没有 tombstone 行。
- **`BProcessManager: Client Died` + `Process: Sending signal. PID ... SIG: 9` 是死亡之后的行为**：
  `attachClientL()` 的 DeathRecipient 收到 binder 死亡回调 → `onProcessDie()` → `record.kill()`。
  system_server 的 `am_proc_died`(17:56:33.774) 早于这条 SIG:9(33.776)。**不要把 SIG:9 当死因。**
- 当前 `BProcessManager` 只有注释说要查 `ApplicationExitInfo`、实际没查；老版 `VProcessManager`
  才打过 `guest died: ... reason=SIGNALED(2) status=11(SIGSEGV)`。已补 `logGuestExitReasonAsync()`：
  API 30+ 异步打 `guest exit: process=... pid=... reason=... status=... desc=...`。
  仍缺 `logcat -b crash` / `/data/tombstones` / `dumpsys activity exit-info`；`--uid=10205` 的默认
  main/system 看不到 debuggerd 的 `DEBUG` 行。
- 该应用带 **Tencent ACE**（`libanogs.so` + `libanort.so`，即 §5.4 那个包）。Release-6 → pre1 新增的
  **NativeBinderHook** 有两个 ACE 可感知的变化：① inline patch `libbinder.so::IPCThreadState::transact`
  （系统库代码被改）；② 拦截**native 线程发起**的 binder 调用（旧 reflect.Proxy 只覆盖 Java 调用），
  用 Java 的 hook 结果回答 ACE 的 native binder 查询。ACE 静默退出很常见。
- xDL 迁移的激活面在当时很小：hide（`preload.c` 注释掉）、crc、mprotect、syscall svc 扫描均未启用或
  无消费者；`libc_hook`、loader 入口（libdl）、LSPlant 的 libart 基址按 xDL 解析结果应与 Release-6 的
  `dlsym`/`dl_iterate_phdr` 一致。唯一真正的新组合：**pre5(`f65e0f7`) 把 inline 从 SHADOWHOOK 改回
  DOBBY**（pre1~pre4 与 Release-6 都是 SHADOWHOOK），而 `box_hook_dobby_has_room` 已改用
  `box_xdl_address_info`（ShadowHook 路径不走 has_room）。若 17:56 构建含 pre5 工作树，先试把
  `BOX_HOOK_INLINE_FRAMEWORK` 改回 `BOX_HOOK_INLINE_SHADOWHOOK`。
- 17:56 在 pre5 提交(18:28)之前；若当时构建的是工作树而非某一 clean commit，还混入了：WindowSessionStub
  的 `findMethod` 修复（native 窗口 hook 首次真正登记，与 `Root Activity attach probe window ended`
  时间吻合）、oat 放行回退、客户端清理。二分时先确认构建源。
- 已修（本会话）：`binder_java.c` 的 `wrap_parcel` 两个 `jobject` 未 `DeleteLocalRef`（native-attached
  线程没有 Java 栈帧，会持续累积并钉住已 recycle 的 Parcel；CheckJNI 已关所以不会 512 abort）。
- **22:12 复现**（客户端模块已迁到 `Bcore/box-server/`）：inline 已按建议回退成 SHADOWHOOK、上面的
  DeleteLocalRef 也已带上，**仍然无声死亡** → Dobby/ShadowHook 与那处本地引用泄漏都不是主因。
  `VmCore: link: unable to ask pid=30163 to quit` 出现在 Client Died 后 2ms，是 `record.kill()` 的
  `LinkNative.quit` 失败（link 客户端已随进程死亡断开）的清理告警，不是死因。
  服务端 `xin.micro.blackboxa64:black` 的 `userfaultfd: MOVE ioctl ... Connection timed out` 出现在
  死亡后 18ms，是服务端自己 ART/uffd + io hook 的已知老问题（§5.7C/§4.3.1），与本访客死亡无因果。
- **exit-info 第一次为空的原因**：查询在 `Client Died` 后约 **10ms** 发起，而 AMS 的
  `noteProcessDiedLocked → AppExitInfoTracker.scheduleNoteProcessDied` 走 `KillHandler` **异步落盘**
  （10-24 旧日志里 guest died 行比 Client Died 晚 ~207ms），且传了 `pid` 过滤；已把
  `logGuestExitReasonAsync()` 改为「按包名 + pid=0 取回 → 按 pid 匹配，重试 300/800ms，再退 null 包名」。
  另可直接 `adb shell dumpsys activity exit-info xin.micro.blackboxa64`（AMS 进程退出记录会保留，
  命令见 `ActivityManagerShellCommand`），以及 `logcat -b crash` / `/data/tombstones`。
- **已拿到死因（dumpsys exit-info，22:12 那局 + 历史）**：`reason=2 (SIGNALED)`、**`status=7` = SIGBUS**。
  - 22:12:02.222 pid=30163 `xin.micro.blackboxa64:p0`；17:56:33.780 pid=9260 `:p1`；
    17:52:57.749 pid=8026 `:p1`（pss 1.3GB/rss 1.4GB）；17:34:46.414 pid=624 `:p0` —— **全是 SIGBUS**。
    老 10-24 日志那次是 SIGSEGV(status=11)，与现在不是同一种。
  - 因此 **不是被 SIGKILL**，也不是之前以为的普通指针 SIGSEGV。`userfaultfd: MOVE ioctl seems unsupported:
    <strerror>` 是 ART 16 QPR **CMC GC** 在 kernel <6.1 上的**正常回退提示**（`MoveIoctlKernelCheck()` 因
    无 `UFFD_FEATURE_MOVE` 直接返回 false，errno 是上一次 syscall 的残留；10-24 旧日志里同样出现过
    `Try again`，当时也照样跑）。它**不代表**旧 `hide/map_hider` 的锁序反转——hide 在 preload 里是关的。
  - 当前最可能：**ART 16 QPR 的 CMC GC userfaultfd（SIGBUS 模式，MOVE 不可用走 COPY 回退）在这台
    5.10 vendor kernel 的 LineageOS 23.2 GSI 上偶发 SIGBUS**；触发点在 `LoadInitBundles` 完成附近
    / 堆增长触发 compaction 时（22:12 与 17:56 都是启动约十几秒后）。SIGBUS 与 `NativeBinderHook` 的
    关系更可能是**它增加了 Java 分配/GC 频率，让 compaction 提前**，而不是它写坏了内存。
  - 决定性验证（不用改代码）：查 `getprop ro.dalvik.vm.enable_uffd_gc`、
    `device_config get runtime_native_boot {enable_uffd_gc_2,force_disable_uffd_gc,use_uffd_move_ioctl}`；
    设 `persist.device_config.runtime_native_boot.force_disable_uffd_gc true`（或
    `device_config put runtime_native_boot force_disable_uffd_gc true`）后**重启**（`SysPropSaysUffdGc`
    读开机缓存的 phenotype）再跑：若不再 SIGBUS → ROM/ART/kernel 的 uffd GC 问题，不是 BlackBox。
    另取 `/data/tombstones` 最新一份：SIGBUS 栈若落在 `libart.so` `MarkCompact`/`SigbusHandler`
    即坐实；若落在 Unity/`libanort`/file mmap 则另查文件截断。
  - 进程自己留的 72 字节 `state`（`setProcessStateSummary`，dumpsys 只显示长度）已加到日志里
    （hex+ascii）。**22:46 那局拿到了**：`148.0.7778.120 ff 0b23e255...7317 ff b20f63...768d`——
    首段是 **Android System WebView 版本**（148.0.7778.120），40 位 hex 与 16 字节二进制像
    WebView 包指纹/崩溃客户端 ID，由 Chromium 的 `ApiHelperForR.setProcessStateSummary` 或游戏 SDK
    写入。只说明**游戏进程里加载了 WebView 148.0.7778.120**（ChillyRoom SDK 登录/公告常用），
    不是死因本身。
  - **22:46 的 `reason=UNKNOWN(0) status=0` 是抓早了**：`AppExitInfoTracker.scheduleNoteProcessDied`
    先落 `REASON_UNKNOWN` 记录，随后 zygote 的 SIGCHLD (`handleZygoteSigChld` → `onProcDied` →
    `updateExistingExitInfoRecordLocked`) 才把 reason/status 写成 SIGNALED + 信号号。已把
    `logGuestExitReasonAsync()` 改成最多 6 次重试（150/250/400/700/1000ms），**直到 reason != UNKNOWN(0)**
    才打印；22:12 的 record 后来在 dumpsys 里就是 reason=2/status=7(SIGBUS)，22:46 应同理。
  - **22:59 新证据（重要）**：`logcat -b crash` 里同一 tid=13709 连续出现上百条
  `F libc : stack corruption detected (-fstack-protector)`，约 150ms 后进程死亡；exit-info 变为
  `reason=SIGNALED(2) status=11(SIGSEGV)`。**这是 native 栈 canary 被覆盖**，不是 ART uffd 的
  SIGBUS，也不是 SIGKILL。`userfaultfd: MOVE ioctl seems unsupported` 仍是 ART 在 kernel 5.10
  上的正常回退提示（同一时刻服务端 :black 也有），不能拿来解释 stack corruption。
  - 22:46 的 `reason=UNKNOWN(0)` 是 `AppExitInfoTracker` 先落 UNKNOWN、随后 zygote SIGCHLD 才补
    SIGNALED（见上条），22:59 已补成 status=11；`logGuestExitReasonAsync()` 现在会一直重试到
    reason 不再为 0，不会再把中间态当结论。
  - **12-17 06:53 再复现**：exit-info `SIGNALED(2) status=7(SIGBUS)`，state 仍是 WebView
  148.0.7778.120；`/data/tombstones` **为空**。说明不能只靠 tombstone：进程里 ART CMC GC 的 SIGBUS
  handler、ShadowHook 2.0.1 的 bytesig（hook 时注册 SIGSEGV/SIGBUS 并链 prev）、Chromium/Unity/ACE
  等都可能把 debuggerd 的 handler 挤掉，或 ROM 的 tombstoned 没出文件；**先看 `logcat -b crash -d`
  有没有 `F libc`/`F DEBUG`**。22:59 是 `stack corruption`+SIGSEGV(status=11)，06:53 是 SIGBUS(status=7)，
  两种信号可能是同一个栈/内存破坏在不同位置的表现，也可能两个独立问题。
- **12-17 12:17 又复现**：`SIGBUS(status=7)`，state 仍 WebView 148.0.7778.120；`/data/tombstones` 无内容。
  12:17 死在 `LoadInitBundles`+`WeaponInfoLoad` 之后约 230ms，仍无 crash buffer/线程名。
- **loader watch 已改成 linker 函数替换（代码改动）**：根因候选是「返回点 DobbyInstrument」——
  `resolve_symbol` 从 `dlsym` 改成 xDL 后，加载入口的调用方从旧日志里的 `<anonymous>` 变成命名库，
  于是 `record_pending_load` 第一次对调用方 `bl dlopen` 后面的任意指令下 DobbyInstrument；任意指令
  重定位可能写坏调用方栈（对应 22:59 `stack corruption`）。
  - 不能替换 libdl 的 `dlopen`/`android_dlopen_ext` 包装（会把 caller_addr 变成我们库的地址，破坏
    bionic 命名空间/类加载器判定）；改为替换 **linker 的 `__loader_dlopen` /
    `__loader_android_dlopen_ext`**（signature 里 `caller_addr` 是显式参数，原样透传）。
  - `hooked_loader_dlopen(filename, flags, caller_addr)` /
    `hooked_loader_android_dlopen_ext(filename, flags, extinfo, caller_addr)` 调原函数后，在**同一线程、
    调用方拿到句柄之前**同步 `dispatch_library_load_observers(filename)`（保住 LSPlt 同步重提交），
    再 `enqueue_scan(filename)` 交给后台 worker 做 svc 扫描；不再有 pending/return-site/deferred 队列。
  - 安装仍用 `box_hook_install_request(force_inline)`；目标用 `box_xdl_linker_sym("__loader_*")`，
    仍过 `target_in_system_mapping`。安装窗口若其它线程抢先进入 replacement，`wait_loader_original`
    自旋等 original 发布（最多 100000 次 sched_yield），等不到才让这次 dlopen 失败。
  - 若这次改动后 22:59 的 stack corruption 消失而 SIGBUS 仍在 → stack corruption 是 loader watch，
    SIGBUS 是另一个问题（ART uffd/WebView）；若两者都消失 → 就是 loader watch。
  - 文档同步：`docs/struct/30-native/05-syscall.md`、`06-crc.md` 的同步 observer 说明已改为指向
    `__loader_*` replacement。
- **12-17 12:28 又复现**：`SIGBUS(status=7)`，state 仍 WebView 148.0.7778.120，死前仍是
  `WeaponInfoLoad`；仍无 crash buffer。
- **12:39 设备属性**：`ro.dalvik.vm.enable_uffd_gc = true`（ROM 编译期强开），
  `device_config runtime_native_boot force_disable_uffd_gc` / `enable_uffd_gc_2` 均 null；已
  `device_config put runtime_native_boot force_disable_uffd_gc true` + `adb reboot`。
  `SysPropSaysUffdGc = (phenotype_enable || build_enable || is_at_most_u) && !phenotype_force_disable`，
  所以 build_enable=true 会被 force_disable 压掉（前提是 device_config 在开机缓存里生效，需重启）。
  验证点：重启后 `device_config get runtime_native_boot force_disable_uffd_gc` 应为 true；跑一局看
  **服务端 `:black` 是否还打印 `userfaultfd: MOVE ioctl...`**（还打印 = 没生效；可再试
  `setprop persist.device_config.runtime_native_boot.force_disable_uffd_gc true` + 重启，或 Magisk
  `resetprop ro.dalvik.vm.enable_uffd_gc false` 后重开 app）。若关掉后不再 SIGBUS，则是 ART 16
  CMC GC userfaultfd 在这台 5.10 内核上的问题（BlackBox 不能替宿主 app 改 ART GC 模式，属 ROM/内核层）。
- **12:32 又一局**：仍 `SIGBUS(status=7)`、state WebView，且这局在 mod 只有两次 `StartRoot` 后就死了
  （比前几局更早），仍无 crash buffer。日志里没有 `hook backend: inline=dobby` / `hooked loader
  __loader_dlopen`，判断是**旧包**（本轮 loader 改动 + DOBBY 回退是 12:30 前后才写到工作区的）。
  重编后先 grep 这两行确认新代码真的在包里，再谈别的。
- **hook.h 已从 SHADOWHOOK 改回 DOBBY（本轮）**：ShadowHook 2.0.1 的 bytesig 会在第一次真正装
  inline hook（= 新的 NativeBinderHook）时注册 SIGSEGV/SIGBUS handler（并链 prev）；DOBBY 不注册。
  这样既能测试「ShadowHook bytesig 是否破坏了 ART CMC GC 的 SIGBUS handler」，也和 pre5 提交
  (`f65e0f7`) 的配置一致；若 DOBBY 下仍崩，再回 SHADOWHOOK。
- **排查重点**：先问清 tid=13709 是谁（tombstone 的 `Thread` 名，或 `logcat -b all | grep 13692 13709`）。
    若它是 `Binder:*` → NativeBinderHook（`hooked_transact`/ShadowHook 内联/JNI）优先；
    若它是 Chromium/WebView 线程 → WebView 148 优先；若它在 dlopen 调用链上 → loader watch 的
    返回点 DobbyInstrument 优先。loader watch 在 `record_pending_load` 现在会 LOGI 出
    `caller=<addr> path=<lib路径> tid=<tid>; instrumenting return site`（以及匿名时的 deferring），
    用它和崩溃 tid 对照：旧版 10-24 日志里调用方全是 `<anonymous>`，返回点从未插桩；若现在出现
    命名调用方，就是「xDL `resolve_symbol` 改到真正 libdl 入口后，返回点插桩变成新路径」的实锤。
  - stack corruption 的其它候选：ShadowHook 2.0.1 的 bytesig 会注册 SIGSEGV/SIGBUS handler（仅用于
    hook 内部兜底，handler 会链到 prev；本项目 MULTI 模式不涉及 shared 的帧栈清理），新 binder hook
    让它真正装上了 inline hook；需要 tombstone 栈确认是 `hooked_transact`/ShadowHook 还是别的库。
- **WebView 排查线索**：WebView 148.0.7778.120 在 Chromium M148 有已知 WebView 高发崩溃
    （`ForEachRenderFrameHostImpl` 的 CHECK 被回退成 DCHECK，见 chromium commit 4e67b5a；社区也报
    148.0.7778.120 有 race/冻结/闪退）。若 `dumpsys package com.google.android.webview` 的
    `lastUpdateTime` 与闪退开始时间吻合，大概率是 WebView 更新引入（或 WebView 启动的 Java/内存分配
    触发了 ART uffd compaction）。验证：`dumpsys webviewupdate` 看 provider；
    `adb shell pm uninstall-system-updates com.google.android.webview` 回退到出厂版本（或换 WebView
    provider / 升级到 >148.0.7778.178）后重启再跑；同时 grep 全量日志里 `WebView|Chromium|
    AwBrowserProcess|crashpad|sandboxed_process` 的时间点（若 WebView 初始化就死在旁边，是触发者）；
    `dumpsys exit-info` 里 `com.android.webview:sandboxed_process0` 若先于宿主 SIGBUS 则是 renderer
    问题，若仍然后于宿主且 reason=13 isolated not needed 则是后果。最终仍靠 tombstone 栈区分
    （libart vs libmonochrome/libwebviewchromium vs Unity）。
- 建议二分顺序：① 加 exit-info 日志后复现，先拿 reason/status；② 注掉
  `NativeBinderInterceptors.install()`；③ inline 回 ShadowHook；④ 若构建含工作树，临时注掉
  `WindowSessionStub.register()`；⑤ 回退 3d3d10c 的 xDL 迁移。若 reason 是 `EXIT_SELF`/`SIGNALED`
  且无 tombstone，优先查 ACE 自退而不是框架内存错误。

### 5.5 栈预算：hook 里的栈按几百 KB 算，不按 8MB
访客**任意线程**都可能进 hook：Kotlin 协程 worker（默认线程栈 1MB 级以下）、Binder 线程、`Runtime.exec` 的
**vfork 子进程直接复用调用线程栈**。
- 教训：`exec/hooks_exec.c` 曾在函数里声明 ≈90KB 定长数组，在 `DefaultDispatcher-worker` 上撞 guard page 崩
  `SEGV_ACCERR`（`x29-sp = 0x15a30 = 88,624 B`，故障地址 `sp+0x120`）。
- 规则：大缓冲放 `.bss`（配原子单飞标志；**vfork 子进程与父进程共享地址空间，不能用会把父线程一起卡死的
  锁**），或用 `char (&x)[N] = g_scratch.x;` 引用数组别名保持 `sizeof`。
- 当前残留：**已清零**。`box_util_normalize_path_in_place`（`common/util.h`，header-only）已改成真正的原地算法；`box_io_apply_redirect_into`
  （`redirect.c`）的映射结果直接写进调用方 `out`。合计省掉约 8KB/hook 调用。
- `0.8.4-W` 把 io/syscall 里剩余的大栈缓冲全部改成 **`thread_local`**（不是 `.bss` + 单飞）：
  `io/redirect.c`（`resolved`/`mapped`）、`io/path_util.c`（`ResolveScratch`、`resolve_at_path` 的
  `buffer`、`fallback_realpath` 的 `absolute`）、`io/hooks_cwd.c`（`reversed`/`mapped`）、
  `io/hooks_link.c`（`target`/`reversed`）、`io/hooks_perm.c`、`io/hooks_temp.c`（`TemplateScratch`）、
  `exec/hooks_exec.c`（`trace_path`/`line`）、`syscall/syscall_hook.c`（`record_pending_load` 的
  `caller_path`）、`syscall/syscall_scan.c`（`is_app_so_path`/`is_worth_scanning` 的 `normalized`）。
  选它的三个理由：① 这些函数都不重入（`exec/exec_env.c` 的 `map_path_list_into`/`map_preload_list_into` 除外，
  在 `hooked_execve` 的单飞区内）；② vfork 子进程与调用线程共享 TLS，但父进程此时被挂起，无并发写；
  ③ 不需要引入新锁（锁在 vfork 里会把父进程一起卡死）。
  **注意** `io/hooks_temp.c` 是唯一需要运行时防重入的：`TemplateScratch::in_use` 为真时直接放弃映射、
  透传原模板（语义损失 = 那次临时文件不虚拟化，不会崩）。

### 5.6 待回归 / 待办（未完成）
1. **release 首次真正走 R8**（`0.8.00`）：需验证宿主启动、插件加载（boxplugin.json 三个 `*EntryClass`）、
   StubActivity/Service/ContentProvider 跳转、mirror 层取隐藏 API、app 自定义 View 在 layout 里 inflate。
2. `io` hook 表从 79 扩到 **100** 条后未经真机回归；重点看 `mount/chroot/quota`、mktemp 家族、`scandir`
   自实现、`statvfs` 字段转换。
3. **`mprotect` hook 若将来要默认打开**，先解决 `DobbyHook(mprotect)` 的地址 0 不确定性（见 §4.5 末条）。
4. `crc` 与检测方是持续对抗：最近一次实测报了 13 项「可执行段被改写」。段级比对是
   `crc32Of(region.start)` **直接解引用自身地址空间**、不经 syscall —— 内存侧天生无效，唯一出路是让**磁盘
   侧**读到与活内存一致的字节。`0.8.10` 已按此重构（§4.6）。启用后按下列日志逐条验：
   - `crc: %zu image container(s) ready`（0 说明磁盘侧根本没法伪装，后面全白搭）
   - `crc: file redirect installed (... raw svc=on ...)` 与
     `crc: self-test ... kernel=<镜像> view=<真实模块路径> fstat_size=<真实大小>`（后两项没还原成真实值
     说明视图层没接上）
   - `crc: instrumented N syscall site(s) in <so> at load time`（N=0 说明检测方 so 里没扫到可插桩的 svc
     站点，只剩巡检兜底）
   - `crc: anonymous syscall stub at %p redirected to gate`（检测方建跳板时被同步改写）

### 5.7 已定位并修复的硬约束（不要改回去）

**A. Dobby / ShadowHook 的页权限**
Dobby 会把目标页强制改成 r-x 且**不还原**（`code-patch-tool-posix.cc::DobbyCodePatch` 里两次 mprotect 的
返回值都不检查、`return kMemoryOperationSuccess` 恒定成功）。原本 rwx 的页（JIT / 自解压 stub / Mod 的
direct-patch 代码）被降权后自写即 SIGSEGV。已按页记录并补回原权限：`syscall_scan.c` 的
`capture_code_pages`(:920) / `restore_code_pages`(:952)，`syscall_hook.c` 与 `crc_svcbridge.c` 的插桩点
都在 `DobbyInstrument` 之后立刻调用（**失败路径也要恢复**，DobbyInstrument 在查重前就已经降过权）。
追加（`0.8.9`）：ShadowHook 的 arm64 补丁更激进 —— 把函数入口页 mprotect 成 rwxp 且**从不还原**，因此新增
`restore_code_pages_strict`(:970, `cd8d66a` 引入)：与 `restore_code_pages` 的区别是后者只补「原本含
PROT_WRITE 的页」，前者**无条件**对每页 mprotect 回 capture 记录的权限。`hook_backend.c` 的
`install_inline()` 对 kShadowhook 腿补丁前 `capture_code_pages(target, 16, pages, 2)`、补丁后无论成败都
`restore_code_pages_strict()`。ShadowHook 的 island（二级跳转）走 `mmap(PROT_READ|WRITE|EXEC, MAP_ANON)`，
本身是匿名 rwxp，这是独立问题、不在修复范围。

**B. `is_short_function_head` 只能用于函数入口**
svc 站点与调用返回点都在函数内部，必须用 `has_terminator_in_head`（只认 ret/br/b）：svc 后面紧跟
`cmn x0,#-4095; b.hi; ret` 是 bionic 的常态，用严格判据会把绝大多数合法站点误判成短函数全部跳过
（`0.7.96` 引入后启动日志连续刷 ~200 行 skip 就是这个原因）。

**C. svc 全量插桩会改写应用 SO 代码字节（`d89ec25..1783807` 闪退根因）**
访客 `com.ChillyRoom.DungeonShooter`（Unity IL2CPP + Mod 的 `libYourSaviour.so` direct-patch）崩在
`Main.StartRoot` 之后。决定性证据是 Mod 自己的日志：
`E Mod_Menu: ProcessPurchase signature-call AOB expected 1 match, found 0` —— Mod 在 `libil2cpp.so` 里按
**字节特征（AOB）**扫描，期望命中 1 次实际 0 次，说明代码字节已被改写；改写者是
`syscall_hook.c:hook_syscall_site` 给应用 SO 里**每一个** `svc #0`（含 -1 站点）都装 `DobbyInstrument`。
修法见 §4.5「按消费者插桩」：`install_hooks()` 不再无条件登记 `__NR_mprotect`，改为跟
`is_all_executive_mem_syscall_hook_enabled()` 走；`open.cpp` 先默认关掉日志、后整体删除（§4.5）；无消费者时
四处整条链路短路：`preload_init`、`scan_after_load`、`on_dlopen_enter`、`on_android_dlopen_ext_enter`
（后两个尤其重要 —— dlopen 的**返回点**本身就落在应用 SO 的调用方里，照样会改写字节）。
仍需注意：`hide/map_hider.c` 的锁序反转会让 ART 的 uffd 操作超时
（`userfaultfd: MOVE ioctl seems unsupported: Connection timed out`），之后 uffd 托管页被访问即 SIGBUS ——
这是**独立的第二诱因**，当前实现已做无锁分类 + 锁外 read，但任何新增的「持锁 + 阻塞 syscall」都会让它复发。

**D. Dobby arm64 重定位只认「LDR 字面量」的两种编码，撞上 LDRSW/PRFM/SIMD 变体直接 `assert(0)` 杀进程**
访客 `com.netease.mc.m4399` 的 `:blackboxa64:p0` 实测 SIGABRT，abort message 就是
`InstructionRelocationARM64.cc:208 ... assertion "0" failed`。根因：`inst_is_ldr_literal` 的判据
`(instr & 0x3B000000) == 0x18000000` **不含** bit26(V) 与 bit30:31(opc)，7 种字面量编码全进同一分支，而分支
里只处理 `opc==0b00`(LDR Wt) 与 `opc==0b01`(LDR Xt)，其余落到 `UNIMPLEMENTED()`
（`external/logging/logging/logging.h:87` = `FATAL` + `assert(0)`）。**插桩是「能装就装、装不了就跳过」的
尽力而为操作，一条不认识的指令 abort 掉宿主应用不可接受**，已改成返回错误码。落点（本地 vendored Dobby，
改 vendored 代码是既定做法）：
- `Bcore/box-native/Dobby-latest/source/core/arch/arm64/registers-arm64.h` 补
  `CPURegister::S(int)`/`D(int)` 两个工厂（`Assembler::ldr(Register,int64_t)` 的 switch 本就有 S/D 分支却
  一直缺工厂，另两个分支永不可达）。
- `source/core/assembler/assembler-arm64.h` 补
  `void load_store(LoadStoreOp, const CPURegister&, const MemOperand&)`（旧 `ldr(rt, src)` 写死
  `OP_X(LDR)` 只能做 64 位通用寄存器载入；**命名刻意避开 `ldr`**，否则与两个既有重载产生歧义）。
- `source/InstructionRelocation/arm64/InstructionRelocationARM64.cc` 新增 `ldr_literal_load_target()` 覆盖
  全部 7 种变体、把 `UNIMPLEMENTED()` 换成 `return -1`、`GenRelocateCode()` 判返回值与
  `ctx.relocated == nullptr` 后 `relocated->reset(0, 0)`。
两个必须记住的坑：① PRFM 的 Rt 位域放的是 `prfop` 不是寄存器号，但 `LoadStore` 写的正是同一段位域，把
code 原样传进去就精确复现；② 重定位后指令已不在原址，PC 相对偏移失效，**所有变体（含 PRFM）都必须
`_ Mov(TMP_REG_0, dst_vmaddr)` 重算地址再 `[TMP_REG_0+0]` 载入**，照抄原指令会读到错位置。
另：simd 用 `CPURegister::S()/D()` 限定名、通用寄存器用 `W()/X()/Q()` 宏 —— `registers-arm64.h:148-150`
有 `#define W(code) CPURegister::W(code)` 这类宏，写成 `CPURegister::W(code)` 会被展开成
`CPURegister::CPURegister::W(code)`（靠注入类名恰好能编译，但别依赖这种巧合）。
失败链是闭合的：`reset(0,0)` → `InterceptRouting::GenerateRelocatedCode()` 只看 `relocated_->size == 0` 判
失败 → `DobbyInstrument` 返回 `RS_FAILED` → `syscall_hook.c:instrument_with_checks` 早已处理
`RT_SUCCESS` 以外的情况。`relo_relocate` 现有两个失败源（认不出的指令、`allocateExecBlock` 返回空指针），
**不要再改回 `UNIMPLEMENTED()`**。

**E. `ComponentInfo.applicationInfo` 绝对不能是 null（跨 binder 必崩）**
`PackageInfo` 过 AIDL 时 `writeTypedArray` 会逐个 `ComponentInfo.writeToParcel`，而它第一句就是
`applicationInfo.writeToParcel(dest, flags)` —— 从 android-5.1.1 到 android-37.0 **没有任何版本判空**
（`dumpBack` 里那个 `if (applicationInfo != null)` 只保护 dump）。`0.7.14`（`c4deefd`）的
`PackageManagerCompat.stripComponentApplicationInfo()` 为压体积把这个字段置 null，于是**任何带
`GET_ACTIVITIES`/`GET_RECEIVERS`/`GET_SERVICES` 的 `getPackageInfo` 都在服务端序列化阶段抛 NPE**：
`Binder.execTransact` 捕获后 `reply.writeException(e)`，客户端 `readException()` 再构造成同名 NPE，栈顶落在
`Parcel.createExceptionOrNull`，看起来像客户端自己崩的（实测
`com.netease.androidcrashhandler.util.CUtil.getVersionName` 直接杀掉 Minecraft PE 启动）。
**现行做法**：`shareComponentApplicationInfo()` 把所有组件的 `applicationInfo` 指向
`PackageInfo.applicationInfo` **同一个实例**。Android 11(API 30)+ 的 `ApplicationInfo.writeToParcel` 首行有
`dest.maybeWriteSquashed(this)`（`PackageInfo` 自己在开头 `allowSquashing()`），2098 份副本压成 1 份 + 每个
4 字节回指；API 23~29 没有 squash，退化成整份写（与 AOSP 原生 `PackageParser.generateActivityInfo` 一致，
不崩）。**别再引入的写法**：① 置 null（必崩）；② 每组件 `new ApplicationInfo(...)`（squash 按实例身份
去重，新实例等于没去重，体积回到 2.9MB）；③ 依赖 `equals/hashCode` 去重（这几个类都没重写）。
另外 `generateApplicationInfo()` 里「host `getApplicationInfo` 失败就 `return null`」已去掉，改为
`catch (Throwable)` + `ai.uid = Process.myUid()` 兜底；`generateComponentApplicationInfo()` 保证组件级调用
永不返回 null（必要时用 `fallbackApplicationInfo()` 造最小壳）。**已知残留**：API 23~29 极端包（数千组件）
仍可能撞 1MB binder 限制得到 `FAILED BINDER TRANSACTION` —— 这是 `c4deefd` 之前就存在的旧限制，**不能再用
「置 null 换体积」来修**，真要解决只能限制返回的组件数或分批取。

**F. service 侧源码必须留在 `Bcore/src/main/jni/link/`，不能挪回 box-native**
`link_service.*` / `link_ancestry.*` 只编进 `libbmlink.so`，box-native 的 `link/` 只放访客侧与两端共用源码。
若把 service 文件放回去，`Bcore/src/main/jni/CMakeLists.txt` 的 `target_include_directories` 三个根会解析
不到 `link/link_service.h`（include 根现为 2 根）；反过来把共用头 `link/link.h` 与 `link_socket.c` /
`link_shm.c` / `link_registry.c` 搬到宿主模块也会让 `libvmpreload.so` 断供 —— 两个 .so 各编一份是靠同一份
源码保证版本一致的。

**G. `BProcessManager.startProcessIfNeedLocked` 的锁范围是冷启动关键路径**
历史写法把 `initLock.block()` 与 `initProcessL()` **都放在 `processLock` 里**，而 `initProcessL` 同步 bind
访客的 `_VM_|_init_process_`，访客侧 `BClient.initProcess` 又调 `VMCore.native_setVpid` → native link 注册 →
`:black` 的 `LinkEncapsulation.resolveByVpid` → `findProcessByVpid`，**要的正是同一把 `processLock`** →
自锁。表现是访客启动凭空多 3 秒，日志三行完全对齐：
`link-sock: request 1 to pid N timed out`（800ms 读不到注册回包）→
`link: clientconfig not received within 3000 ms` →
`Long monitor contention ... startProcessIfNeedLocked(BProcessManager.java:112) ... for 3.012s`；锁一放开
注册立刻成功。
**规则**：`processLock` 只保护两张索引的读写，**任何 binder / provider / 系统服务调用、
`ConditionVariable.block()`、`Process.killProcess`、link socket 请求都必须在锁外**。现值：登记在锁内
（`newRecordLocked`），`initLock.block()` 与 `initProcessL` 在锁外；等待方醒来若发现 `client == null` 说明
初始化方失败，重新进来接管。配套新增 `ProcessRecord.initializing` —— 只有它为 true 时等 `initLock` 才有
意义，否则是「已登记但没人唤醒」的陈旧记录，直接接管并 `open()` 旧闸门放行还挂在上面的等待者（失败路径
以前根本不 `open`，`initProcessL` 抛异常时调用者会永久阻塞）。`killAllByPackageName` / `killPackageAsUser` /
`onProcessDie` 的 `record.kill()` 同样挪到锁外（注释早就这么写，代码没做到）。另外 `:pN` 的 pid 改由访客在
provider 回包里自报（`_VM_|_client_pid_`），不再每次 `getRunningAppProcesses()` 全量枚举。
排查同类问题先搜「`synchronized (processLock)` 之外的慢调用有没有被包进去」。

**H. `shadowhook_init failed: 12 - Init linker mod failed` ≠ 「配置里开了 shadowhook」**
现象：每个进程启动都刷三行 `shadowhook_tag: shadowhook init(...) , init-errno: 12, real-init: yes` →
`hook backend: shadowhook_init failed: 12 - Init linker mod failed` → `PLT hook disabled` →
`preload: PLT hook backend is unavailable; continuing with the inline backend (dobby) only`，但
`hook/hook.h` 里 `BOX_HOOK_INLINE_FRAMEWORK = kDobby`、`BOX_HOOK_PLT_FRAMEWORK = kBytehook`，**根本没人启用 ShadowHook 的
inline 腿**。原因：`bytehook_backend.c` 的 `ensure_initialized()` 必须先 `shadowhook_prepare()` ——
ByteHook 1.1.x 的「自动 hook 新加载的 so」完全建立在 ShadowHook 的 dl-init/dl-fini 监视上
（`bh_task_manager.c` 直接 `shadowhook_register_dl_init_callback`，`libbytehook.so` 的 `DT_NEEDED` 里也有
`libshadowhook.so`）。所以 **PLT 腿 = ShadowHook 的 linker 模块**，它一失败整条 PLT 腿就废，普通符号全部
静默退回 Dobby inline（功能还能跑，代价是改代码页、island 耗尽、rwxp 页权限这些问题全部复发）。
errno 12 只有一个来源：`shadowhook.c` 的 `if (0 != sh_linker_init()) GOTO_END(INIT_LINKER)`。
`sh_linker_init()` 三步都可能失败，**先看新版日志里的第二条 LOGE 判定是哪一种**（为此
`shadowhook_prepare()` 现在会在 init 期间把 debuggable 打开，把 libshadowhook 自己的 `linker: ... FAILED`
诊断打出来，结束后恢复）：
- a. `dlopen("libshadowhook_nothing.so")` 找不到。ShadowHook 2.0 用它触发 linker 的 soinfo 布局扫描
  （load_bias/name/phdr/phnum/constructors_called 偏移全靠这次加载扫描确定）。该库由 ShadowHook AAR
  附带（1112 字节空壳，**不能删**），且必须能被按名找到 —— 访客进程搜索路径只有 `LD_LIBRARY_PATH`(=shim
  目录)+系统目录，所以它在 `SHIM_LIBRARIES` / `HIDDEN_LIBRARIES` 里。
  **⚠️ 0.9.2 曾在这里加过「`shadowhook_prepare()` 里先自己 dlopen 这个库预加载一次」，那是错的，已于
  0.9.6 删除**：扫描里认 `load_bias` 的分支带 `val_5 == 0`（`soinfo::constructors_called` 仍为 0）的条件
  （`phdr`/`phnum` 分支没有），提前 dlopen 会把 `constructors_called` 置 1，`sh_linker_init()` 里那次
  `dlopen` 走「已加载」路径、`call_constructors()` 一进去就 return，扫描拿不到样本 →
  `memory_scan_pre, check offsets FAILED, -1, -1, 0, 8, -1` → errno 12。**预加载不但没用，还会把本来
  能成功的宿主进程一起弄坏。** 现在这个库只由 `sh_linker_init()` 自己首次加载；`probe_library_loadable()`
  只在 `SHADOWHOOK_ERRNO_INIT_LINKER` 分支里、init 已失败之后调用，纯粹用于区分「库加载不了」和
  「soinfo 布局扫描失败」两种日志。
  **探测本身不用 `dlopen`（0.9.33 起）**：改为 `box_xdl_probe_loadable()` —— 先查 linker 的已加载表，
  未加载时走 xDL 的 `XDL_TRY_FORCE_LOAD`（找到 linker 的 `do_dlopen` 并用**系统库的** caller addr 调）。
  `dlopen("libshadowhook_nothing.so")` 在插件那种独立命名空间里必然失败，会把「库没解包」误报成
  「扫描失败」；xDL 这条路径两种原因分得开。
- b. 系统 linker 不是 AArch64（Houdini / 32 位兼容层）→ `sh_linker_check_arch()` 拒绝。进程内无法修，
  只能接受「纯 inline」。
- c. linker 的 soinfo 布局扫描失败（新 Android 改了 `call_constructors` 附近字段）→ 只能等 ShadowHook 升级；
  本项目已固定在 2.0.1。
**不要**用「把 `kPltFramework` 改成 `kNone`」来消这条日志 —— 那会连 ByteHook 一起关掉，io 表 ~100 个符号
全部退化成 inline，正是 `0.8.10` 冷启动 SIGSEGV 的配置。

**I. 虚拟空间里「pm 拿不到已安装应用」= 参数解码器错位，不是数据源问题**
现象：访客里 `PackageManager.getInstalledApplications()` 只有自己、`getActivityInfo(自己的组件)` 抛
`NameNotFoundException`、桌面类访客 `LauncherApps.getActivityList()` 全空。根因不在服务端
（`BPackageManagerService` 一直有数据），错在客户端 `BinderInvocationStubX` 的 Parcel 解码 —— 它把
`ComponentName`/`Intent` 直接交给 `CREATOR.createFromParcel()`，**没跳过 AIDL `writeTypedObject` 的 presence
int**，参数整体前移 4 字节，末尾 `dataPosition()==dataSize()` 校验必然失败，于是安静退化成「纯转发」→ 真实
PMS 不认识虚拟包。同时旧代码「hook 返回 null」与「hook 没处理」不可区分（`if (result != null)`），无法表达
「正确答案就是 null」；结果按**运行时类型**回写（声明 `void` 的多写一个 int、声明 `List<String>` 的写成
ParceledListSlice），客户端整条 reply 错位。
同类第二个坑：`replaceFirstAppPkg` 改错了参数 —— `LauncherAppsStub.invoke()` 原本对每个事务都调它，而
`ILauncherApps` 的签名是 `(callingPackage, 目标包名, ...)`，第一个「装着」的 String 恰好就是**目标**包名，
改成宿主包名后 hook 再也认不出「这次问的是虚拟应用」。**改包名只能在转发路径上做（`forward()`），判断路径
必须看原值。**
改法：`hook/AidlParcelCodec` 统一「按方法声明类型编解码 + 编码变体自协商」（Parcelable presence / Bundle
typed 两种变体，命中后缓存在方法级 `MethodInfo`）；`BinderMethodHook` 增 `returnsNullResult()`；
（历史：`BinderInvocationStubX` 已删除；其思路保留在 `NativeBinderRegistry` 与 `AidlParcelCodec` 里。）
**注意 `data` 指针语义**：`IPCThreadState::writeTransactionData()` 发出的长度是
`Parcel::ipcDataSize() == max(mDataSize, mDataPos)`、缓冲区始终是 `mData`（偏移 0），所以「调用方把
dataPosition 推到末尾」**不影响**转发；显式 `setDataPosition(0)` 只是让状态收敛。

**J. `LitePackageManagerStub` 的 hook 必须按「守卫类型」分流，混用会打到宿主自己**
`checkCallerIsSameApp(pkg)` 类守卫换包名即可过；`checkCallerIsSystem()` / 只认 `MANAGE_*` 权限的换包名无用，
只能给类型正确的默认值。**最容易踩的是「会改状态」的三个接口**：
`setPackageStoppedState(pkg, stopped, userId)`、`revokeRuntimePermission(pkg, perm, userId)`、
`setApplicationEnabledSetting(pkg, state, flags, userId, callingPackage)` —— 第一个参数是「作用在谁身上」而不是
callingPackage，**改成宿主包名会停用/吊销宿主自己（不可逆）**。虚拟包在真实 PMS 里不存在、本来也无从停用，
正确处理是对虚拟包 **no-op 假装成功**、其余包原样透传（见 `NoOpForVirtualHook`，用 `ThreadLocal` 记录
「本次是否命中虚拟包」，因为 `returnsNullResult()` 是方法级常量）。同理 `getSharedLibraries` 要用
`VirtualOnlyHook` 而不是全局空切片；`getFlagsForUid`/`getPrivateFlagsForUid`/`isUidPrivileged` **不要** hook
（入参是 uid 不是包名，访客与宿主同 uid）。

**K. `getPackagesForUid` / `getNameForUid` 返回类型不同，不能共用一个 hook**
前者 `String[]`，后者 `String`。旧实现共用「返回 `String[]`」的 hook，按声明类型回写时 `String[]` 被
`String.valueOf()` 成 `"[Ljava.lang.String;@1f2a"`，访客任何一次 `PackageManager.getNameForUid()` 都拿到垃圾
串。AIDL 里三个名字要分清：`getPackagesForUid(int)→String[]`、`getNameForUid(int)→String`、
`getNamesForUids(int[])→String[]`（旧的 `getNamesForUid` 是笔误，**那个方法不存在**，注册了也永远不命中）。

**L. `hooks.put(name, hook)` 是 `Map.put`：同名重复注册会静默覆盖，且「看起来注册成功」**
历史（已随迁移消失）：旧 `addMethodHook` 也是 `Map.put`，踩过 `LocationManagerStub` 的
`addNmeaListener`/`removeNmeaListener` 与 `ISmsStub` 的 13 个 `*ForSubscriber`、`HookManager` 里重复的
`addInjector(new JobServiceStub())`。现在每个 `XxxStub.register()` 自己建 `HashMap`，重复 key 会直接在
`register()` 里覆盖 —— **排查手法**：对每个 stub 抽 `hooks.put("name"` / `put(hooks, ..., "name"` 看同名次数，
并核对名字是否在对应 `IXxx.aidl` 里真实存在（不存在的方法登记了也永远不会命中）。

**M. `AidlParcelCodec` 是唯一的编解码实现（历史：`InvocationBridgeBinder` 与 `BinderInvocationStubX` 各有一份副本）**
那两套 bridge 已经随 dynamic proxy 体系**全部删除**，现在只剩 `NativeBinderRegistry.dispatch` 调
`AidlParcelCodec`。保留下来的两条仍是硬约束：
- hook 抛异常时按 AIDL 约定 `reply.writeException()`，**不要**转发一份 `data`（那时指针已在末尾或已被消费，
  对端会解出全零参数）。
- 返回值/out 参数里的 Parcelable 一律带 `PARCELABLE_WRITE_RETURN_VALUE`（`InputChannel`/`SurfaceControl`
  靠它做 `dispose()`，传 0 会泄漏 native 资源）。

**N. lsplant `UnHook` 在 java-debuggable 运行时 SIGSEGV（debug 构建专属）**
`Bcore/lib-lsplant/lsplant-6.4-331-standalone.aar` 是上游 1dc6ef5（模块化 + NDK r30）之后的构建产物，
**已含 `05289b5 Fix IsBackup`，只缺 `06bd341 Fix UnHook erasing the backup before it is encoded`**，
而 maven/git tag 顶到 v6.4，没有任何含该修复的发行版 —— 升级依赖无解。
崩溃机理：宿主是 debuggable 包 → 访客进程 ART 在 `Runtime::Start` 里把 `JniIdType` 定成 `kIndices`
（`CanSetJniIdType()` 只认 `kSwapablePointer`，**运行期改不回去**）→ lsplant `UnHook` 里那行裸
`env->FromReflectedMethod(reflected_backup)` 走 `JniIdManager::EncodeMethodId(ArtMethod*)` →
`EncodeGenericId` 用 `GetIdOffset(t->GetDeclaringClass(), …)` 算下标再取数组（无越界检查）。
backup 是 DexBuilder 现造类里复制出来的 ArtMethod 副本、不在任何方法表里，下标越界 →
`#00 JniIdManager::EncodeGenericId<ArtMethod>` / `#04 liblsplant.so (lsplant::v2::UnHook+728)`。
lsplant 自己的对策是 hook `EncodeGenericId` 把 backup 换回 target（`IsBackup()`），但 v6.4 的 `UnHook`
**先**从 `hooked_methods_` 删掉 backup 注册、**后**才做这次编码 → `IsBackup()` 必然落空。
修法（`jni/lsplant/lsplant-unhook-guard.{h,cpp}`，`lsplant-bridge.cpp` 里 hook/unhook 前后包一层）：
Java 字段 `java.lang.reflect.Executable#artMethod`(`J`) 与 ART 的 `mirror::Executable::art_method_`
**是同一块存储**，`ArtMethod::FromReflectedMethod` 就是读它。于是 Hook 成功时按 target 的 ArtMethod
指针登记 backup 的全局引用，`UnHook` 前把 backup 对象的 `artMethod` 临时改成 target 的指针（编码结果与
上游 06bd341 修复后逐比特一致），`UnHook` 后无条件还原（老 `HookHandle.invokeOriginal` 仍可用），
仅成功时注销登记。**用 `UsesOpaqueIds()` 探测：指针模式直接短路不动行为**（判据 `env->FromReflectedMethod
!= 字段值`），日志 tag `LSPlantGuard` 打印 `JNI id type: opaque|pointer`。
**不要**改成「桥接层自己 Dobby hook `JniIdManager::EncodeMethodId` + 自建映射」：要在 libart 里多装一层
inline hook，而 `EncodeGenericId` 已被 lsplant 自己 hook，风险与收益不成比例（试过，已回退）。
同一方法只能有一条 LSPlant hook（§3.7），所以登记表按 ArtMethod 指针一对一即可。

**O. 「连接断开」≠「进程退出」：`onLinkClientGone` 不能无条件回收子孙记录**
症状：启动 vapp 时反复弹宿主「BlackBox64 没有响应 [关闭应用][等待]」，点「等待」几秒后又弹，但 vapp 本身跑起来
并没有功能性异常。**ANR 的对象其实是访客进程**（AMS 视角属于宿主包名，所以弹窗写 BlackBox64），证据是那一段
日志里唯一一次 SIGQUIT 落在访客主线程（`JNI [NCCrashHandler] start -1 sig=3`），宿主 UI 主线程全程没卡。
根因是一条自激链：子进程 `exec` 自己 → 旧镜像的 link socket 随 `SOCK_CLOEXEC` 关闭 → 服务端读到 EOF 照样回调
`onLinkClientGone(pid)` → 记录被摘掉 → 但 `execve` **保留 pid**，新镜像几百微秒后带着新镜像重连注册，上报的
父 vpid 是 `BOX_VPID` 里的值，而那个值是**上一代镜像按自己的 vpid 写进去的** → `findByVpidLocked` 查不到（刚被
自己摘掉）→ 打 `no process record for the parent vpid N; cannot register pid P` 并回 `kErrPermission` →
客户端 200/400/800/1600/2000ms 退避重试、每轮还多花 800ms request 超时 → 白等到 `kBootstrapWaitMs=3000` 超时，
`link: clientconfig not received within 3000 ms`。日志里每个 `sh` 子进程生命期恒为 ~3.07s、spawn 间隔 ~3.09s
**严格串行**，就是这个 3 秒超时（不是有东西在等它，是它自己把启动主线程的时间预算吃光了）。
判据与落点（`BProcessManager`）：① `onLinkClientGone` 先读内核判断进程是否真没了，**活着就保留记录**（打
`link of pid N dropped while the process is alive (exec); kept its records`）；② `createChildProcess` 里同一个真实
pid 已有记录、且上报的父号等于**该记录自己的 vpid** 或**该记录登记的父 vpid** 时，直接复用原记录（打
`child process pid P re-registered as vpid N`），不再另分配号 —— 这一条同时堵死了历史上那条自指记录
（`vpid=100 && parentVpid=100`，成因是老的 replace 分支先摘记录再让 `getUsingChildVpidL()` 又把同一个号发出来）；
③ 存活判定**必须看 `/proc/<pid>/stat` 的状态位**（`Z`/`X` 算死），只 `File("/proc/<pid>").exists()` 不够：进程
退出时内核先关 fd（socket 就在那一刻断的）、之后才被父进程 `wait` 掉，没收尸前 `/proc` 条目一直在；
④ 真退出后不会再有回调，靠 `sweepDeadChildRecordsLocked()` 在后续注册/断开时顺手收记录，否则记录与 vpid 会
一直占着；⑤ 老的 replace 分支已挪到「父记录与 vpid 都确实拿到之后」，失败路径不再先删后弃。
**别改回去的写法**：`onLinkClientGone` 里无条件 `pidsSelfLocked.remove`；把 `/proc` 存活判定换成 `isProcessAlive
(record)`（后者先在平表里认出这条记录就直接返回 true，永远为真）；给 `RedirectSnapshot` 加 `parentVpid` 让
`exec_env` 下发父号（试过，语义不严谨且要同步 `PathRedirect.java`，已整批回滚）。
**排查入口**：`grep "reclaimed .* child record(s)\|no process record for the parent vpid"` 成对出现即中。

**P. `fake_prop` 的值复制必须复刻 bionic，`strncpy` 的补齐语义会写穿调用方栈**
症状：网易 Minecraft PE（`com.netease.x19`）/易盾壳（`com.netease.android.protect.StubApp`）在
`attachBaseContext` 里 `System.loadLibrary("androidmainruns")` 加载自家 dex2c 加固 so，so 内
`JNI_OnLoad` 打一句 `I [Dex2c] : ** start check dbg.....` 之后立刻 `F libc : stack corruption
detected (-fstack-protector)` → `Fatal signal 6 (SIGABRT)`，`Abort message: 'stack corruption
detected (-fstack-protector)'`。tombstone 里 `#00 abort / #01 __stack_chk_fail / #02-#04` 全在**访客自己的
so**（SELinux 下不可读），`#05 art::JavaVMExt::LoadNativeLibrary` —— 崩溃帧完全落不到框架里，
所以第一直觉会误判成「网易壳的自我校验/反调试触发」（本项目 §5.2 就有一条同类误判）。
根因在 `hide/fake_prop.c` 的 `copy_value`，原先写：
`strncpy(dest, value, dest_size - 1); dest[dest_size - 1] = '\0';`
`strncpy` 是**补齐**语义：src 短于 n 时把剩下字节全填 0，于是**无论值多长都必然写满 `dest_size`
（= `PROP_VALUE_MAX` = 92）字节**。而 bionic 从不补齐 ——
`SystemProperties::ReadMutablePropertyValue` 是 `memcpy(value, pi->value, len + 1)`，只写
strlen+1；属性不存在时 `SystemProperties::Get` 只写 `value[0] = 0`（1 字节）。
关键在于 `__system_property_get(const char* name, char* value)` **没有长度参数**，调用方缓冲区
开多大完全由「真实值有多长」隐含决定，现实里大量调用点（加固壳检测代码、老 SDK）用很小的栈数组，
在真机上永远不溢出。我们一次命中就写 92 字节 = 几十字节的栈溢出，canary 校验点在**调用方**函数
返回处，所以我们自己的帧早就退栈了，栈里什么都看不到。
修法：严格复刻 bionic 只写 strlen(value)+1、永不清零补齐（`copy_value` 改为
`strnlen` + `memcpy` + 单个 NUL，并返回实际写入长度，供 `hooked_get`/`hooked_read` 当返回值用）。
**同一条约束另一面**：伪造值应与真实机型同量级。默认表（`ro.product.brand=samsung`、
`ro.product.model=SM-F9560`、`ro.product.device=q6q`、`ro.product.manufacturer=samsung`）的字节数
都不超过真机 Samsung 会报出的长度，所以任何能在真机 SM-F9560 上正常工作的调用方在这里也不会溢出；
往表里塞明显更长的值会重新引入这类崩溃；`box_hide_set_property` 只挡住 `>= 92`（`BOX_HIDE_MAX_FAKE_VALUE_LENGTH`），
不去和真实值比长度 —— 默认表在 hook 装好前就写入，那时无法问真实值。
**布局问题已通过「不做类型混淆」彻底消掉**：更早的版本让 `hooked_find` 把表项地址当 `prop_info*`
交出去，于是表项必须逐字节对齐 bionic（`serial` → `value[92]` → `name[]`，`static_assert(sizeof==96)`）、
serial 还必须编成 `valuelen << 24`。第二轮把 `find`/`serial`/`wait` 全部撤掉之后，这些约束**全部作废**：
表项回归普通结构体 `{ std::atomic<uint32_t> version; char name[128]; char value[92]; }`，
没有 `static_assert`、没有 `used` 字段（名字非空即占用）、serial 原样透传真实值。
**别改回去的写法**：
- `copy_value` 里用 `strncpy`/`memset` 补满整个 `dest_size`；
- 恢复 `hooked_find` / `hooked_serial` / `hooked_wait`，或任何自造 `prop_info`、按 bionic 偏移解析指针的做法；
- 在读路径（`lookup_value`）里加锁；
- 在 `hooked_*` 体内打 LOGx。
**已知残余面（有意为之）**：`__system_property_foreach` / `__system_property_find_nth` 仍看到真实值。
**排查入口**：`LOGW "fake_prop: table full, drop ..."`、`LOGE "fake_prop: missing original for get=%d read=%d read_callback=%d"`（槽位空 → 透传失效 → 未伪造属性读成空串，属致命退化）、
`LOGI "fake_prop: installed %zu hook(s)"`（现在是 3，日志里若还是 5/6 就是旧版本）。

**Q. 本库的 fd 关闭必须清 fdsan 属主表，裸 `syscall(SYS_close)` 会毒化整张表**
崩溃长相与崩溃点无关，极易误判：`E fdsan : failed to exchange ownership of file descriptor:
fd N is owned by Parcel 0x..., was expected to be unowned` → `fdsan_error` → abort，栈顶
落在 `libbase.so` 的 `unique_fd_impl::reset` / `ReadFileToString` / `unwindstack::Maps::Parse`，
真正写坏表的地方在**之前**、完全另一处代码。

机制（AOSP `libc/bionic/fdsan.cpp` + 设备 `libc.so` 反汇编确认）：
- fdsan 在用户态维护稀疏表 `fd 号 -> uint64 属主 tag`（`FdTableImpl`，>128 时 mmap 二级表）。
  tag 低 56 位是属主对象地址，高 8 位是类型（Parcel / unique_fd / FILE / ……），
- 只有 `close()` 会清表：设备上 `close` 就是 `mov x1, xzr; bl android_fdsan_close_with_tag@plt`，
  即**固定以 expected_tag=0 认领**后关。表项为 0 = unowned，非 0 且不等于 expected → `fdsan_error`；
  应用默认级别 `ANDROID_FDSAN_ERROR_LEVEL_FATAL` → `async_safe_fatal`，进程当场 abort。
- **`dup2`/`dup3` 完全不碰 fdsan 表**，只维护 fdtrack：dup 覆盖一个带 tag 的号时，tag 原样留给
  新文件。裸 `syscall(SYS_close)` 同样绕开，内核关了 fd 但表项留着。fd 号随后被复用，任何假定
  「新 fd 是 unowned」的代码（`unique_fd::reset`、`unwindstack`、`Parcel`）都会撞上这条陈旧记录。

修法（`common/syscall_util.c` 顶部 fdsan 一节的 `fdsan_owner_tag` / `fdsan_forget_owner`）：
- `sys_close()` 改为先 `android_fdsan_get_owner_tag(fd)` 取属主 tag，非 0 就
  `close_with_tag(fd, tag)`，没有该符号（API < 29）才回落裸 `syscall(SYS_close)`。
- `sys_open`/`sys_openat` 成功后 `fdsan_forget_owner(fd)`，把新 fd 号的陈旧 tag 清成 unowned。
- 新增 `sys_dup2()`（先清 new_fd 的 tag 再 `__NR_dup3`），替换 `io/hooks_open.c` 的 `dup2` 与
  `crc/crc_snapshot.c` 的裸 `__NR_dup3`。
- `hide/map_hider.c` / `crc/crc_memread.c` 的 `hooked_close` 先 `sys_fd_forget_owner(fd)` 再转交
  原函数（它们各自的 real 可能是 libc 或另一层 hook，不能假设已经清过）。
- **`dup2`/`dup3` 成功返回的是 new_fd，不是 0**。`crc_snapshot.c:refresh_memfd_locked` 原来写
  `if (syscall(__NR_dup3, temp, slot->stable_fd, 0) != 0)`，等于每次成功都当失败。
**别改回去**：把 `sys_close` 写回 `syscall(SYS_close, fd)`；新增任何裸 `syscall(__NR_close)`；
新增 `#include <android/fdsan.h>`（minSdk 23 下该头会把 29 的声明整段裁掉，只能自己写 weak
声明：`extern int android_fdsan_close_with_tag(int, uint64_t) __attribute__((weak));`）。


**R. exec 环境组装必须逐条检查 `final_env` 容量；路径映射不得泄漏 errno**
- `exec_env.c::box_exec_build_exec_env` 的 `final_env` 是定长 512 槽（`BOX_EXEC_MAX_ENV`），
  `BOX_EXEC_ENV_CAPACITY=511` 留结尾 NULL。旧代码只在 `inject_guest` 分支做了一次
  `env_count + 4 > CAPACITY` 的粗检查，非 inject 分支（普通 `execve` 也常带
  `LD_LIBRARY_PATH`/`DT_RUNPATH` 改动）追加 `LD_LIBRARY_PATH`/`LD_PRELOAD` 时不再检查 →
  envp 接近 511 条时 `final_env[512]` 越界写（.bss 里紧邻 `ld_library_path`）。修法：
  每追加一条（vpid / library_entry / preload_entry）前都判 `env_count >= BOX_EXEC_ENV_CAPACITY`，
  满则置 `overflow` 并最终返回 NULL（调用方沿用原 envp）。
- `io/redirect.c` 的 `apply_redirect*` / `redirect_at_path_buf`、`open_filter.c`、
  `view_filter.c` 是**纯路径翻译/视图修正**，入口保存 `errno`、所有出口恢复：内部
  resolve 的 `sys_getcwd`/`sys_readlink` 失败不能把 errno 泄漏给真正调用 libc 的业务
  （例如 `open()` 成功却留下 `ENOENT`）。`hooked_*` 自己的裸 syscall 失败路径照常设置 errno。
- `io/redirect.c` 的 `g_resolved`/`g_mapped`、`io/path_util.c` 的 `g_absolute`、
  `exec/hooks_exec.c` 的 `trace_path`/`line` 已去掉或合并：每线程静态 TLS 从 ~79KB 降到
  ~63KB（bionic 静态 TLS 从线程栈切，§5.5）。相对路径 resolve 改用 `PathArena` 槽后，
  一次 `apply_redirect_buf(相对路径)` 占 2 槽（out + resolved），8 槽仍只覆盖单层调用。
- `exec/hooks_exec.c::build_argv` 的 `argv[1]` 读取加了 `argv[0] != NULL` 守卫；
  `trace_exec_failure` 在 CAS 失败且全局已记为负时关闭自开 fd 并返回（不再泄漏 fd / 绕过失败标记）。

- `link_client.c::apply_remote_config` 改为一次 `box_io_configure_redirect()` 提交整组配置
  （同一把锁内写完全部字段、只发布一个快照）：原来的 5 个 setter 会各自发布半成品快照，
  并发进 hook 的线程可能看到「internal_prefix 已生效、host_package 还没到」，把宿主自己的
  `/data/data/<host>` 也映射进虚拟树。单个 setter 仍保留给 `vpid` 等增量更新。
- `io/hooks_cwd.c` 与 `io/hooks_link.c` 的反向/目标临时串改用 `PathArena` 槽
  （`box_io_reverse_redirect_buf` / `box_io_scratch_path_slot`），每线程静态 TLS 再少 12KB；
  `path_util.c` 的 `/proc/self/fd/%d` 改手工拼接（去掉 vfork 子进程里的 `snprintf`）；
  `hooks_exec.c::trace_exec_failure` 改裸 `syscall(SYS_getpid/SYS_write)`；`exec_util.c`
  的直接 `sys_pread` 与 `exec_shim.c` 的 `sys_read`/`write` 遇 EINTR 重试。

**S. hook.h 的后端选择必须用 `#define` 数值；SIGBUS 真凶是 libanogs.so 裸 syscall 装未初始化 SIGBUS handler，preload 已加 seccomp guard**
- `hook/hook.h` 里 `BOX_HOOK_INLINE_*` / `BOX_HOOK_PLT_*` 原来是 `enum`，而
  `hook_backend.c` 用 `#if BOX_HOOK_INLINE_FRAMEWORK == BOX_HOOK_INLINE_SHADOWHOOK` 做编译期选择。
  未定义成宏的 enum 标识符在 `#if` 里恒为 0，所有比较都命中第一个分支：实际一直是
  **ShadowHook inline + ByteHook PLT**，`hook backend: inline=dobby plt=bytehook` 的名字也是错的。
  改成 `#define` 数值后配置才真正生效；当前（0.10.12 待发）选 **DOBBY inline + BYTEHOOK PLT**。
- **LSPLT 后端当前不可用**：配置成 `SHADOWHOOK+LSPLT` 后 guest 启动 2s 内
  `Fatal signal 11 ... liblsplt.so (CommitHook())`，回退 ByteHook；修好前不要选 LSPLT。
- **SIGBUS 根因（0.10.12 调试会话实测）**：
  - 锁屏设备上需要让访客 Activity 显示在锁屏之上（`ControlApiReceiver lock_overlay` +
    `DebugInputBridge` 读 `files/force_show_when_locked` 标记）才能跑到游戏加载；
    崩溃就在 `LoadInitBundles` / `WeaponInfoLoad` 附近（后段能进登录 UI/Lua 初始化）。
  - 用 seccomp `SECCOMP_RET_TRAP` 临时抓**所有** `rt_sigaction(SIGBUS)` 的 `si_call_addr`/LR 后，
    抓到真凶：**游戏自带的 `libanogs.so`** 线程从它自己的代码里发出裸 `svc`：
    `rt_sigaction(SIGBUS, &act, NULL)`，其中 `act.handler=0x7c94...` 是一个未对齐的 libc
    代码地址（不同 run 落在 `wcstof+277` / `wcstod` / `iswupper_l` 等），`sa_flags=0`。
    `libanogs.so` 是应用 native 库，不走 libc/libsigchain 的 `sigaction`/`signal`/`sigaction64`，
    所以之前这些用户态 hook 和 logger 都抓不到。它把 kernel SIGBUS handler 换成这个垃圾地址后，
    UnityMain 等线程下一次收到 SIGBUS 就被内核直接跳到该地址，PC 对齐异常（`BUS_ADRALN`）死亡
    （`esr=PC Alignment`，`lr=vdso`，backtrace #00 是该 libc 符号）。
  - 不能把 `rt_sigaction(SIGBUS)` 全堵：全堵会连 bionic debuggerd/linker64 的
    `have_siginfo()` 测试和 Unity/WebView/ART 的合法安装也拦掉，出现
    `F DEBUG` 每 0.3s 循环并最终 SIGSEGV。只拦 **raw/非 libc/linker** 的安装是对的。
- **最终修复**：`Bcore/box-native/src/main/jni/preload.c` 的 `run_modules()` 最前面
  `box_sigbus_guard_install()`：
  - 在 guest `LD_PRELOAD` 构造函数（比 Java `VMCore.load` 更早、代码加载前）解析
    `/proc/self/maps` 中 `libc.so`/`linker64` 的可执行区间，安装 SIGSYS 处理器和 seccomp 过滤器
    （`PR_SET_NO_NEW_PRIVS` + `SECCOMP_SET_MODE_FILTER`，优先 `TSYNC`，失败退回当前线程；
    构造函数时进程单线程，后续线程会继承）。
  - BPF：`nr==__NR_rt_sigaction && args[0]==SIGBUS && args[1]!=0` 且
    `instruction_pointer` **不在** libc/linker64 可执行区间内时 `SECCOMP_RET_TRAP`；其余 allow。
    这样 libc `sigaction`/`signal` 走 libc 的实现、linker64 `__dl_sigaction`、debuggerd 全部照常，
    只有 `libanogs.so` 这类应用库直接发的裸 syscall 被拦。
  - SIGSYS handler 校验 `si_code==SYS_SECCOMP && si_syscall==__NR_rt_sigaction && x0==SIGBUS`，
    记录 `blocked raw rt_sigaction(SIGBUS)`（最多 8 条，含 caller/act/handler/flags），
    然后 `x0=0`、`pc=si_call_addr+4` 跳过该 syscall，假装成功（调用方 oldact 为空）。
    其他 SIGSYS 链回安装前的 handler；`SA_ONSTACK` 使用 64KB 静态 altstack。
  - 不要回收成“全堵 SIGBUS handler”：那会把 debuggerd/Unity/WebView 一起拦死。
- 调试期看到的 `Scudo ERROR: invalid chunk state` / `stack corruption (-fstack-protector)` 只在
  额外装了 crash-logger、信号 hook、seccomp 调试的构建里出现；去掉这些调试注入后，崩溃稳定是
  PC 对齐的 SIGBUS，不能把调试注入的伴生破坏当成根因。
- `BProcessManager.logGuestExitReasonAsync()` 原来按 `processName` 兜底匹配历史 exit-info，
  会命中旧记录（错误显示 CRASH_NATIVE/旧 timestamp）；已删掉该兜底，只按 pid 精确匹配。
- 验证要点（开发者手动）：logcat grep `sigbus guard: installed with` 应看到装上了几条 libc/linker
  区间；跑游戏若再出现 `sigbus guard: blocked raw rt_sigaction(SIGBUS) ... handler=0x...` 说明拦住了
  libanogs 的 bad handler，预期不再在 WeaponInfoLoad 后闪退，并能进入登录 UI。若仍崩，下一嫌疑是
  Unity/WebView 覆盖了 incfs/ART 的 SIGBUS 链，而不是 libanogs。
- 当前 ControlApiReceiver 额外保留 `lock_overlay`（写标记文件让访客 Activity 在锁屏上显示，默认关闭）；
  `wake`/`launch_app`/`exit_app` 等调试 API 见 changelog。更早的 crash logger / signal hooks /
  seccomp tracer 调试代码已全部撤掉。

- **后续真机进展（0.10.12 调试续）**：
  - TSYNC + NEW_LISTENER 必须同时带 `SECCOMP_FILTER_FLAG_TSYNC_ESRCH`，否则 EINVAL；带上后主线程一次
    `seccomp(...NEW_LISTENER|TSYNC|TSYNC_ESRCH)` 可把所有已存在线程同步到同一个 listener。
    Linux 5.10 不允许同一线程叠加两个带 listener 的 filter（EBUSY）；fork/exec 子进程会继承 filter
    但共享父进程 listener，supervisor 需按 `request.pid` 查 `/proc/<tgid>/maps` 并读目标进程内存，
    对非本进程的 SIG_DFL/handler 放宽，否则会误拦正常子进程。
  - 只拦 `SIGBUS` 不够：libanogs 在登录前用同一未初始化 struct 连续给 **SIGABRT/SIGSEGV/SIGILL/
    SIGTRAP/SIGBUS (6/11/4/5/7)** 装垃圾 handler。只拦 SIGBUS 时真实 SIGSEGV 仍会跳垃圾地址。
    现在过滤器 trap 所有 `rt_sigaction(act!=NULL)`；supervisor 对致命信号要求
    `flags & SA_SIGINFO`、handler 对齐且在目标进程可执行映射内（libc 内也允许，靠 flags/对齐），
    `SIG_DFL/SIG_IGN` 直接放行。自测（主线程传 handler=0x1000 flags=0）已验证：返回 0 且内核
    SIGBUS handler 保持 incfs（0x7c870ccb18 flags=4），说明 USER_NOTIF 的“假成功”确实没执行 syscall。
  - 堵掉致命信号垃圾 handler 后，游戏能过 `LoadInitBundles`/`WeaponInfoLoad` 并到 `now Scene_Login`，
    但暴露 **真实崩溃**：ByteHook+fakeBuild 开时在 `libGLESv2_adreno.so+0x2e7034`（UnityGfxDeviceW，
    LR 像被破坏）、fakeBuild 关时在 `system/lib64/libgui.so`（binder/RenderThread 的 BufferQueue
    BLAST/ConsumerBase 空指针，多线程）；DOBBY+PLT NONE 时在 libunity 附近 PC=0。说明这是
    load 末尾/进入登录场景时的真实内存/图形问题，不是 libanogs handler 本身；fakeBuild 与 PLT
    开关都会改变现场。NativeBinderHook 不能整体关闭（否则 ShortcutService 抛 package mismatch，
    Java 进程直接死）。
  - 锁屏覆盖层（`DebugInputBridge` 读 `force_show_when_locked` + `showWhenLocked`）可能是图形崩溃的
    变量：设备 `deviceSecure=true`，自动锁屏后无人工解锁跑不到登录段。新增调试命令
    `keep_awake`（DebugWakeActivity 保持前台+`FLAG_KEEP_SCREEN_ON` 并请求解除 keyguard）和
    `launch_real --es package com.ChillyRoom.DungeonShooter`（宿主按真实安装包直启，绕过 BlackBox），
    需人工解锁一次后做两组对比：①解锁后关 lock_overlay 跑虚拟游戏；②直启真实包看是否同样在
    Scene_Login/GL 崩。若真实包也崩 → 游戏/mod/ROM（Adreno/ACE）问题；若不崩 → BlackBox 侧。
  - 当前 `preload.c` guard 仍保留自测/最多 128 条 allow/block 诊断日志，便于这轮对比；结论明确后再收敛。
- **0.10.12 续（round 5，解锁对比）**：
  - guard 已升级为拦截**所有** `rt_sigaction(act!=NULL)`；致命信号要求 `SA_SIGINFO`+对齐+可执行映射。
    自测通过；libanogs 的 SIGABRT/SIGSEGV/SIGILL/SIGTRAP/SIGBUS 垃圾 handler 全部被拦。
  - 设备已人工解锁后，**去掉 lock_overlay 在非锁屏下跑虚拟游戏仍然崩**（`pid 23857`，0.1s 死在
    LoadInitBundles 后，CheckJNI `CheckMethodID` 调 libunity 的 jmethodID），故锁屏覆盖层不是根因。
  - 非 debuggable debug 构建（临时 `debug { debuggable false }`，已回退）确认**不再出现
    `Late-enabling -Xcheck:jni`**，但仍崩在 UnityGfxDeviceW PC=0 + libgui BLAST 空指针；CheckJNI 不是根因。
  - 逐个排除：fakeBuild（关仍崩 libgui）、ByteHook PLT（NONE 仍崩 libunity PC=0）、WindowSessionStub
    （关仍崩 EGL/BLAST）、`libYourSaviour.so` 原生（loader hook debug-block 成功但游戏仍崩，已移除
    该临时阻断代码）、libanogs/libanort 整体（loader block 后游戏直接 CRASH(4)，**必须加载**）。
  - 当前大量崩溃现场是**跨子系统的内存破坏**表现：Scudo `invalid chunk state when deallocating` 于
    `art::jni::JniIdManager::EncodeMethodId`（UnityMain），以及 EGL/Adreno、libgui/BLAST、
    libunity 空函数指针。`Scudo` 地址形如 `0x200007bcc...`（不合法 top-byte tag），疑似堆/栈被改写。
  - **真实安装包可直启**：`ControlApiReceiver launch_real` 改为经前台 `DebugWakeActivity` 中转
    `startActivity`（后台广播直启被 BAL 拦），日志确认 `DebugWake: launched real package`，设备
    显示方向切到 2196x1080。真实包 UID=**10210**（宿主/guest 是 10205），现有 logcat `--uid=10205`
    看不到真实包日志；`getHistoricalProcessExitReasons` 对 10210 返回 SecurityException（需要 DUMP）。
    需要用真实包日志或人工观察确认它是否也崩。
  - 新增调试命令：`launch_real --es package <包名>`、`keep_awake`、`real_status --es package <包名>`
    （最后一个读 own uid 进程/ps/proc，受 hidepid 限制看不到别的 uid）。`lock_overlay` 默认关；
    DebugInputBridge 在 marker 存在时于 `onActivityCreated` 应用 showWhenLocked + `FLAG_KEEP_SCREEN_ON`。
  - **重点疑点**：设备 SystemWebView `148.0.7778.120`（Chromium M148，§5.7E 已知高崩溃版本）。
    WebView 无法禁用（block_webview 后 UniWebView/WebView 构造直接崩）。若真实包也崩，优先
    downgrade/uninstall-system-updates WebView 或升级 provider；若真实包正常，则继续查 BlackBox
    的 NativeBinderHook/JNI（box_binder_java_dispatch + Parcel 包装）是否破坏 ART 堆。
- **0.10.12 续（round 6，真机对比与根因收敛）**：
  - 用户提供真实包 `real.log`（uid 10210），确认**真实安装包正常进入 Scene_Login 并持续运行**；
    同样加载 `libanogs/libanort`、WebView 148.0.7778.120、Mono/IL2CPP、模型/Adreno，Mod 正常 attach。
  - 解锁 / 非 debuggable / 关 fakeBuild / 关 WindowSession / 关 binder（`binder_off` 连 ShortcutService 异常一起吞）/ 关 io（`no_io`）/ 关 exec（`no_exec`）/ 关 hide / 关 guard（`no_guard`）逐一组合测试，**访客进程都在 WeaponInfoLoad 后 0.2~1s 崩**；`no_guard` 时直接是
    `status=7(SIGBUS)`，说明真实故障（SIGSEGV）早于/独立于 guard，guard 只是阻止 libanogs 垃圾
    handler 把 SIGSEGV 二次变成 SIGBUS。
  - 所有崩溃现场都是**跨子系统随机内存破坏**：`BufferQueueProducer::dequeueBuffer→RefBase::decStrong`、
    `ConsumerBase::onFrameAvailable`、`BLASTBufferQueue::makeReleaseBufferCallbackThunk`、
    `eglSubDriverAndroid/eglSwapBuffers`、`libGLESv2_adreno` LR 高位畸形（如 `0x0025e2f9...`）、
    `CheckJNI CheckMethodID` 坏 jmethodID、`Scudo invalid chunk`（`JniIdManager`）。
  - `DebugInputBridge` 加 ActivityLifecycle/SurfaceView/WindowFocus 观测：崩溃前 **Activity 一直
    resumed、surface 未 destroyed、windowFocus=true、布局 2340x1080 与真实包一致**，排除锁屏/
    surface 正常销毁；崩溃前 0.1~0.4s 总有 WebView chromium 子进程启动（但即使 no_exec/no_io 该子进程
    不加载 VmCore、父进程仍崩，非 exec hook 因果）。
  - **libanogs 在 `LoadInitBundles` 完成时再次批量调用裸 `rt_sigaction(6/11/4/5/7)` 装垃圾 handler**
    （guard 日志 `blocked invalid signal=...`），紧接 0.1~1.4s 内进程 SIGSEGV/SIGBUS；ACE 已知策略：
    检测到虚拟环境「立即闪退」（Tencent ACE 官方反虚拟机说明）。真实包正常，虚拟包在 ACE 检查点后
    随机崩，怀疑点已收敛到 **Tencent ACE 反虚拟化/自毁反应**，而非 BlackBox hook 写坏内存。
  - 尝试启用 hide（`box_hide_preload_init()`，map_hider 3 hooks/self-check ok/fake_prop/phdr）后仍崩；
    map_hider 仅拦 libc `read`，ACE 可用裸 syscall 读 maps，且父进程/UID 等仍可被识别。
  - guard BPF 已收敛为**只通知标准信号 1..31**，放行实时信号（如 33，Unity/Adreno 渲染线程会反复
    rt_sigaction，USER_NOTIF 会同步阻塞并刷日志），保留对 4/5/6/7/11 垃圾 handler 的拦截。
  - 所有临时诊断开关（binder_off/no_io/no_exec/enable_hide/no_guard/minimal_binder/block_*/rename_file/
    real_status）及 DebugInputBridge 的观测日志已清理；保留 SIGBUS guard、所需 debug API（含 `launch_real`/`keep_awake`/`lock_overlay`）与干净构建通过。
  - 结论：**SIGBUS 根因已修复**（libanogs 垃圾 handler）；若要访客游戏继续运行，需解决 Tencent ACE
    的反虚拟化检测/响应（可能超出纯 BlackBox userland 修复范围，需产品层面规避或如 ACE 所允许的
    白名单/环境），或改测无 ACE 的应用验证 BlackBox 本体。
### 5.8 「所有文件访问」对访客一律伪造为已授予（`AllFilesAccess`）
`MANAGE_EXTERNAL_STORAGE`：访客与宿主同 uid、包名却是访客自己的，系统按访客包名查 appops/权限必然回未授予，
MT 管理器这类 App 会因此禁用整个文件管理功能。落点（全部只在 `isVirtualProcess()` 内生效）：
`Environment.isExternalStorageManager(File)` 先问 appops（`OP_MANAGE_EXTERNAL_STORAGE` = **92**，R 之前是别的
op，所以全部逻辑过 `BuildCompat.isR()`），`MODE_DEFAULT` 才退到 `Context.checkPermission` →
`IActivityManager.checkPermissionForDevice`。三处同时放行：`AppOpsManagerStub`/`SmtOpsManagerStub`
（`AllFilesAccessAppOpHook`）、`ActivityManagerStub` + `PermissionManagerStub` + `LitePackageManagerStub`
（`AllFilesAccessPermissionHook`），外加 `PackageManagerCompat.generatePackageInfo` 把
`requestedPermissionsFlags` 的 `REQUESTED_PERMISSION_GRANTED` 位标上。
**返回值形态是这条链上最容易踩的坑**：`checkOperation*` 恒返回 int，但
`noteOperation*`/`startOperation*`/`noteProxyOperation*` 的返回类型在版本间变过（早期 int，较新版本是
`SyncNotedAppOp`，框架会立刻读 `getOpMode()`），写死任何一种都会在另一端 `ClassCastException`。
`ActivityThread.sPermissionManager`（Android 11+ 私有静态字段）必须主动换掉，否则 `getPermissionManager()` 的
静态缓存会让 hook 失效；该字段已补进 `mirror.android.app.ActivityThread`，老 ROM 上 `RefClass` 解析失败时
保持 null。`PermissionCacheCompat` 里额外关掉 `disablePackageNamePermissionCache` 与 `disableAppOpModeCache`
（两个独立缓存，只关 `sPermissionCache` 不够；后者 Android 16 才有，低版本静默失败可接受）。

### 5.9 已结案（历史条目，留一行以免重复排查）
- `ContentProviderDelegate.injectHook()` 的注释代码**不恢复**：已由 `ContentProviderStub` /
  `SettingsProviderStub` 的 `wrapper()` 方案取代，注释块与 `mProvider` 字段已删，`init()` 里
  `instanceof Proxy` 判断也已放开。
- 根目录 `libduckdetector.so`（1.7MB）已 `git rm --cached` 并补 `.gitignore`（文件仍在工作区）。
- `preload.c` 里讲已删除 `quit`/`fatal` 模块的注释已改写（两个模块及其「绕过门控」特例都已移除）。
- 根目录 0 字节 `TODO` 已删；真实待办统一记在本文件 §5。
- `Bcore/module.md` 里 `<-main<-share //待实现` 指向从未存在的 `:main` 模块，已改写为实际分层。

### 5.10 插件目录重构（`0.8.12`）留下的约束
`examplePlugin/` → `plugins/plugin-kirito/`、`boxdebug/` → `plugins/plugin-boxdebug/`，并以 kirito 为蓝本重置
`plugins/plugin-example/` 模板；三个模块的 `build.gradle` 收拢到 `gradle/plugin-common.gradle`（按有无
`src/main/cpp/CMakeLists.txt` 自动切 native 构建）；`settings.gradle` 用 `projectDir` 重定向保持平铺模块名。
**`plugin-boxdebug` 的 java 包名 `com.boxdebug` 故意没改** —— `core/HookRecord.java:102` 用
`frameClass.startsWith("com.boxdebug.")` 过滤自身栈帧，改包名会静默让浮窗把自己的调用也记进日志。
详见 §1 / §2.1 / §3.6。

### 5.11 plugin-boxdebug 的 Native space（Java space / Native space 双模式）
在 `plugins/plugin-boxdebug` 里加了一整层 native 调试能力，UI 顶栏可在 **Java / Native** 两个
space 间切换（`Storage.getSpace()` / `setSpace(int)`，`SPACE_JAVA=0` / `SPACE_NATIVE=1`，默认
Native）。两个 space 的标签页**共用同一组下标**，含义按当前 space 解释：

| 下标 | Java space | Native space |
|---|---|---|
| 0 | 搜索（DexKit 类） | so 库（模块 → 符号） |
| 1 | 收藏 | Native Hook（hook + 调用记录） |
| 2 | 日志 | 内存（搜索/查看/写/附近 hex） |
| 3 | 设置 | 设置（共用） |

native 层（`src/main/cpp/`，产物 `libboxdebug.so`，Java 侧 `com.boxdebug.nativebridge.NativeBridge`
用 `System.load(<pluginDir>/lib/arm64-v8a/libboxdebug.so)` 显式加载，失败则整体降级为
`NativeBridge.isAvailable()==false`，不影响 Java space）：

- `memory_tool.{h,cpp}`：`read_maps()`（解析 `/proc/self/maps`）、`read_self_memory()`
  （**必须走 raw `syscall(__NR_process_vm_readv, ...)`** —— 宿主 `crc/crc_memread.c` 把 libc 版
  `process_vm_readv` hook 成 pid==self 时返回 sanitize 过的字节）、`write_memory()`
  （mprotect 加写 → memcpy → 还原，失败退 `/proc/self/mem` + pwrite）、`search_range()`
  （1 MiB 攒块 + `pattern_size-1` 跨块重叠，数字类型按自身宽度对齐，Float/Double 用相对误差）、
  `filter_addresses()`、`hex_dump()`。
- `elf_image.{h,cpp}`：`read_symbols(bias, path, max)`。**主路径解析内存里的 ELF**
  （ELF header → PT_LOAD 求 `min_vaddr` → PT_DYNAMIC → `.dynsym`），所以从 APK 直接映射的 so
  也有导出符号；符号数从 `DT_GNU_HASH`（bloom → buckets 取 max → chain 找最低位 1）或
  `DT_HASH` 的 nchain 推出，退化为 `strtab - symtab` 距离估算。`path` 可打开时再追加文件里的
  `.symtab`（只有未 strip 的 so 有）。**传进来的 bias 是 maps 里 offset 为 0 的那条映射起始地址**，
  内部 `load_bias = bias - align_down(min_vaddr)`（`min_vaddr` 通常 0，但不能假设）。
- `native_hook.{h,cpp}` + `native_hook_asm.S`：`kMaxHooks=24`。Dobby 要求 replace 函数签名与
  目标一致，C 里写不出通用签名，所以汇编写 24 个跳板 `bd_stub_0..23`，`g_stubs[]` 是
  `dobby_dummy_func_t` 表。跳板保存 x0–x9 + q0–q7 + x29/x30（栈帧 0xE0），x0–x7 在栈上连续
  布局，直接当 `uint64_t args[8]` 交给 `bd_record_call`；**跳转前 `add sp,sp,#0xE0` 还原 caller sp**，
  所以 >8 参数 / va_list / 结构体返回都正常。返回值靠「把 x30 改成续点 `bd_resume_N`」捕获，
  续点调 `bd_record_return` 拿回真实 lr 再 `br`。线程本地 `g_pending[]`（LIFO，深度 64）配对
  入参与返回值；记录是 1024 项环形缓冲（`seq` 判覆盖、`returned` 判完整，`take_calls` 遇
  未返回就 break 保序）。
- `jni_bridge.cpp`：JNI 名固定 `Java_com_boxdebug_nativebridge_NativeBridge_native*`，返回
  `|` 拼好的 `String[]` / `long[]` / `byte[]`，Java 侧 `split("\|", n)` 解析。

Java 侧新增：`core/{ValueType,SoModule,SoSymbol,MemoryRegion,NativeHookInfo,NativeCall,SavedAddress}.java`、
`core/NativeDebug.java`（符号缓存 + 400ms 轮询拉调用记录，只有存在监听者时才轮询）、
`core/MemorySearch.java`（后台单线程扫全量映射）、`layout/{ModulesScreen,NativeHooksScreen,MemoryScreen}.java`
（新页面）、`layout/{Sheet,ActionSheet,InputSheet}.java`（统一弹层），`DebugPanel` 重写为
space 感知并实现新的 `ScreenHost`（`getSpace()` / `showSpace(int)` / `showSheet(Sheet)` /
`openMemory(long, ValueType)`）。

**踩坑记录**：`ActionSheet` 的动作按钮原来排成一行，值类型选择有 7 个选项会被压成细条，
已改成每行最多 3 个；`NavIconView` 的 `icon` 字段改成可变（`setIcon(int)`）以便切 space 换图标。
**包名坑**：`native` 是 Java 关键字，不能做包名（`import com.boxdebug.native.NativeBridge;` 会报
`错误: 需要<标识符>`），所以原生桥放在 `com.boxdebug.nativebridge`，JNI 符号也随之是
`Java_com_boxdebug_nativebridge_*`。

**不用 gradle 的静态校验办法**（改完插件想先确认能不能过编译，但不想跑 gradle 时）：
```
CP=/home/micro/android-sdk/platforms/android-37.0/android.jar \
   :Bcore/box-share/build/intermediates/compile_library_classes_jar/release/bundleLibCompileToJarRelease/classes.jar \
   :Bcore/box-client/build/intermediates/compile_library_classes_jar/release/bundleLibCompileToJarRelease/classes.jar \
   :Bcore/box-native/build/intermediates/compile_library_classes_jar/release/bundleLibCompileToJarRelease/classes.jar \
   :Bcore/android-mirror/build/intermediates/compile_library_classes_jar/release/bundleLibCompileToJarRelease/classes.jar \
   :<gradle caches>/transforms/*/transformed/dexkit-2.2.0-api.jar \
   :<gradle caches>/transforms/*/transformed/lsplant-*-api.jar
javac -d /tmp/out -encoding UTF-8 -cp "$CP" $(find plugins/plugin-boxdebug/src/main/java -name '*.java')
```
SDK 平台目录是 `android-37.0`（不是 `android-37`）；`xin.micro.blackbox.lsplant` 与
`xin.micro.blackbox.dexkit` 只在 **box-native** 的 classes.jar 里。native 侧同理可用
`$NDK/28.2.13676358/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android24-clang++`
加 `-fsyntax-only -std=c++17 -I. -IDobby-latest/include` 快速过语法（`.S` 用 clang `-c`）。

### 5.12 plugin-boxdebug 多进程选一 / 完整参数 / 跨启动收藏（`0.9.6-W`）
三件事一起做的（`boxplugin.json` versionCode → **5**）：

1. **同一时刻只有一个 Debug**。访客应用跑多进程时，以前每个进程都建一套浮窗 + 状态文件。
   **不能用 `ActivityManager.getRunningAppProcesses()` 枚举兄弟进程** —— 宿主
   `ActivityManagerStub` 会把整组访客进程换掉，看到的是假的。改成文件注册表：
   `core/ProcessRegistry.java` 定时往 `getPluginDataDir()/peers/<pid>-<startedAt>.json`
   写心跳（`ProcessPeer`，> 6s `STALE_MILLIS` 无心跳即判死并删除），`target.json` 记唯一调试目标
   （`{instance, chosen, by, updatedAt}`）。
   **选举规则必须是所有进程各算各的也得同一结果**（`compareRank`：主进程优先 → startedAt 小 →
   pid 小 → instanceId 字典序）；早期写法是「没有 target 就认领自己」，两个进程同时启动会写出
   两个目标 = 两个 Debug，已废弃。选举前还要求进程表**连续 `REQUIRED_STABLE_TICKS`(=1) 轮不变**
   （`stableTicks` + `signature(peers)`）：两个进程几乎同时起来时第一轮可能各自只看到自己。
   收敛阶段心跳用 `FAST_HEARTBEAT_MILLIS=350L`，`settled`（自己是 target 或场上只有自己）后
   退回 `HEARTBEAT_MILLIS=1500L`。`choicePending = 本进程是 target && 存活进程 >1 &&
   !chosen`，只有 target 进程弹 `layout/ProcessPickerSheet`（多选会变成两个浮窗），选完
   `chosen=true`，其余进程安静待命。`DebugOverlay.showProcessPicker()` 返回 boolean：
   没有悬浮窗权限且 Activity 还没 resume 时挂不上浮窗，**返回 false 并把 onDismiss 存进
   `pendingPickerDismiss`**，`onActivityResumed` 里 `retryPendingPicker()` 重试——应用冷启动时
   插件常比 Activity 早起来，一次失败就放弃的话用户永远看不到选择器。
   `DebugOverlay` 通过 `DebugPanel.setProcessPickerDelegate(...)` 把 `showProcessPicker` 注入面板，
   顶栏徽标与设置页的「选择调试进程」都走同一个 picker 实例，不会再叠出第二个。`DebugSession` 拆成两段：
   构造函数只建组件，
   `activate()` 才 `volumeKeyWatcher.start()` + 恢复 Hook + 弹选择器，`deactivate()` 里
   `overlay.hide()` + `volumeKeyWatcher.stop()` + `hooks.suspendAll()`（卸 Hook 但**保留**
   Storage 里的自动 Hook 记录）。顶栏新增 processBadge（`com.game:remote` 缩成 `remote`，
   点一下重选）。

2. **参数完整显示**。`core/ArgsFormatter.java` 原来对任何非基本类型返回 `Object?`、String 只留
   80 字符，是用户抱怨的根因。现在：CharSequence 原样（上限 `MAX_ARG_LENGTH=4000`）、
   数组 / Collection / Map 递归展开（`MAX_DEPTH=3`、`MAX_ELEMENTS=64`）、其他走 `toString()`
   失败退 `类名@hash(toString 失败: X)`、`IdentityHashMap` 挡自引用、整条上限
   `MAX_TOTAL_LENGTH=12000`；每个参数带 `[i] ` 前缀。`LogsScreen` 调用行副标题改成参数预览
   （压单行 + 120 字符），点进去「调用详情」看全文。

3. **跨启动保存**。`Entry.onLoad` 从 `api.getPluginDir()` 改为 **`api.getPluginDataDir()`**
   —— 前者在插件升级时会被整个删掉，这就是「收藏跨版本丢失」的根因。新增
   `core/StoredMethod.java`（className/methodName/descriptor/returnTypeName/paramTypeNames/
   constructor + `favorite` / `autoHook` 两个**独立**标记），`Storage` 新增
   `KEY_METHODS="methods"`。`HookRegistry.hook()` 成功即 `storage.setAutoHook(md, true)`，
   `unhook()` 则置 false（用户主动取消别下次又挂回来）；`restoreStoredHooks()` 在
   `activate()` 时用 `ClassSearch.findMethod(className, descriptor, cb)` 从 dex 找回
   `MethodData` 再挂（`findMethod` 故意不走 `parse()` 的系统包过滤——用户明确收藏过的类
   就算在框架包里也允许恢复）。`DetailSheet` footer 变三个按钮（关注类 / **收藏方法** / Hook）。
   **取消收藏只清 favorite 位**（`Storage.setMethodFavorite(String,boolean)`），不能用
   `removeStoredMethod`，否则会把同一个方法的自动 Hook 记录一起删掉。
   多进程共用一份 state 文件，所以 `Storage.reloadIfModified()`（比 `lastModified` + 内容指纹）
   在 `activate()` 和每次音量+ 打开浮窗前各对一次，避免切换调试目标后被旧快照覆盖。

### 5.13 plugin-boxdebug 默认 Java 空间 / 收藏页快捷按钮 / 横屏侧栏 / 方法搜索
接着 §5.12 的第二批小改动（`boxplugin.json` versionCode 仍为 5）：

1. **默认空间改成 Java**。`Storage` 字段初值 `space = SPACE_JAVA`，`load()` 里
   `optInt(KEY_SPACE, SPACE_JAVA)`——类搜索 / 方法 Hook 是最常用入口，老用户已经存过
   `space` 的不受影响（只有缺这个键的新文件才会走默认）。
2. **收藏页行内快捷按钮**（`layout/FavoritesScreen.java`；最初做成
   `setOnItemLongClickListener` 长按，用户明确要求「不再用长按事件 改为按钮 这样更清晰」，
   已改）：类行在原「取消关注」前插入 `Ui.smallButton("搜索")` → `host.openClassSearch(className)`；
   方法行在 `!hooked` 时插入 `Ui.smallButton("Hook")` → `hookMethod(StoredMethod)`（hooked
   时不出这个按钮，让位给原有的「取消 Hook」）。`hookMethod` 先判 `hooks.isHooked(descriptor)`
   （已挂就只提示，不重复 hook），否则 `classSearch.findMethod(className, descriptor, cb)`
   找回 `MethodData` 后 `hooks.hook()`；成功/失败都用 `host.showInfo(...)` 反馈（插件内不引入
   Toast，保持 UI 依赖只有自己那套 `Sheet`）。按钮之间用 `rightMargin = Ui.dp(context, 6)` 隔开。
3. **横屏工具栏挪到左侧**（`layout/DebugPanel.java`）：布局骨架是 main(垂直) → `topBar`(46dp)
   + `body`(weight 1)；`body` 里竖屏放 `navBar`(50dp，水平) + `navDivider` + `content`，
   横屏改成 `navBar`(46dp 宽，**垂直排列**，4 个 tab 各 weight 1) + 竖直 `navDivider` + `content`。
   `applyOrientation(boolean)` 会 `body.removeAllViews()` + `navBar.removeAllViews()` 后按新方向
   重建，并把 `currentTab` 置 -1 再 `showTab(active)` 强制重建内容。触发点三个：构造末尾、
   `onConfigurationChanged`、**`onSizeChanged`**（浮窗挂在 Activity 层时不一定收到
   `onConfigurationChanged`，用 `width > height` 兜底）。横屏时竖向只有 ~400dp，两行工具栏会把
   列表挤没，所以必须侧移。
4. **类搜索页的「→ 方法搜索」模式**（`layout/SearchScreen.java`）：第一行 input + 「搜索」，
   第二行 `actionRow` = 「关注」+ 弹簧 `View`(weight 1) + 右侧 `modeButton`。`methodMode` 打开后
   搜索按钮变成在当前 `current` 类里按方法名过滤（`filterMethods(keyword)` 只保留
   `member.method`，匹配 `title` / `fullSignature` 的 toLowerCase contains），状态行显示
   `匹配 N / 总数 个方法`；四个控件挤一行在竖屏会被压成细条，所以拆两行。`searchFor(String)`
   （从收藏页跳转进来）会强制关掉方法模式，保证先看到类。

### 5.14 plugin-cfxf：超凡先锋碰撞体悬浮窗（`0.9.6-W`）
给目标游戏 `com.netease.cfxf.m4399`（libGame.so build `0x12E0`）做的碰撞体读取插件，只声明
`clientEntryClass`（模板的 `MainEntry`/`ServiceEntry` 已删）。**纯自读内存、不 hook 任何东西**，
所以没有 Dobby 依赖（对比 boxdebug 的 native space）。

- `src/main/cpp/` 四个 TU + 一个头目录：`include/cfxf/collision_reader.h`（公共 API，开发者提供）、
  `offsets.{h,cpp}`（`offsets::V55()` 返回 `Layout`，全字段 `std::size_t`）、`collision_reader.cpp`
  （完整 Reader：15s 上限 / guard 复核 / 三角网格读取）、`snapshot_text.{h,cpp}`（场景定位 + 文本渲染）、
  `jni_bridge.cpp`。产物 `libcfxf.so`。
- **场景定位不依赖 hook**：`snapshot_text.cpp` 扫 `/proc/self/maps` 找 `libGame.so` 基址（**只认
  `offset == 0` 的段**，加固/重排时首段不一定是基址），再按四轮扫 `imageBase+worldVtable`：
  ①so 自身可读段（命中的**值**才是 world 指针）→ ②匿名可写堆 → ③其他可写映射 → ④剩余只读段
  （②③④ 命中的**地址**即对象起点，因为对象首字段就是 vtable）。**这两种语义不能混**，早先统一
  成「命中地址」导致模块段永远扫不到。校验用「vtable 正确 + 默认等级合法 + 等级 vtable 正确」。
- 扫描预算 `Budget`：`kScanBudgetBytes = 1024MB` 与 `kScanBudgetMs = 4000` 墙钟，任一用尽即停；
  失败后 `kScanCooldownMs = 5000` 冷却才重扫（每 2s 重扫整堆会把游戏卡死）。全失败还给
  `firstCandidate`（首个 vtable 匹配的候选）做**降级读取**，让 `collision_reader` 报出链条断点，
  比只显示 "scene unavailable" 有用得多。
- **基址自检在扫描之前**：读 `imageBase + 0x12E0` 的 20 字节构建指纹，不匹配就直接返回「偏移表
  V55 与游戏版本不符」+ 实际/期望指纹，不再浪费 4s 扫堆。
- `/proc/self/maps` 用 `std::upper_bound` 二分做地址→映射查询（几千段线性扫会把时间全吃掉）；
  失败时 `RenderFailure` 摊开全部中间量（基址/指纹/三轮扫描字节与命中/level 命中/首个候选/耗时/
  读取通道计数），并 dump 候选地址前 64 字节供人工比对 vtable。
- **自读内存必须走 raw syscall**：同 §5.11，`ReadSelf()` 用
  `syscall(__NR_process_vm_readv, getpid(), ...)`，不能走 libc 版（被 crc 模块 hook）。
- `options.maxMilliseconds = 5000`、`readTriangleMeshes = true`；`kMaxTextBodies = 40`、
  `kMaxTextShapes = 8`，Java 侧传 `MAX_BODIES = 12`。
- Java：`ClientEntry`（`onLoad` 只 load so，**即使 native 加载失败也 return true**，浮窗照样起来并显示
  失败原因）→ `NativeBridge`（`System.load(<pluginDir>/lib/arm64-v8a/libcfxf.so)`）→
  `CfxfOverlay`（收起态小胶囊 / 展开态面板，`REFRESH_INTERVAL_MS = 2000`，读取跑在
  `HandlerThread("cfxf-capture")` 上，防重入）。挂载策略同 boxdebug：优先
  `TYPE_APPLICATION_OVERLAY`，无权限退回 `android.R.id.content`。
- **拖动与点击共存**：`installDrag` 消费 `ACTION_DOWN`（否则非 clickable 容器收不到后续 MOVE/UP），
  未超过 slop 就抬手时自己补 `performClick()`；拖动量与 slop/起点/原点都存在 `float[2]`/`int[2]`/
  `boolean[1]` 局部数组里，**不要改成 `AtomicBoolean` 或实例字段**（早期草稿留过 `dragged` 字段和
  `dp(density, …)` 双参调用，都是编译不过的残留）。
- `/proc/self/maps` 用 `fopen(path, "r")`，不是 `"re"`（`e` 是 GNU 扩展，缺少时 open 直接失败）。
- 构建/安装脚本 `plugins/cfxf-build-install.sh`（`:plugin-cfxf:packagePlugin` → push zip →
  `ControlApiReceiver` 的 `install` 广播）。

---

## 6. 无害日志噪音（别当 bug 查）

- `VA-HookManager: checkEnv: XxxStub is bad env`、`getWho() returned null/threw, skip injectHook`
- `Attempt to remove non-JNI local reference`、`ashmem: Pinning is deprecated`
- `CursorWindow: Failed to read row …`（访客自身 SQLite 查询越界）
- `avc: denied …`（SELinux 对 guest 的正常限制，`permissive=0` 也常见）
- `FileNotFoundException: /system/build.prop EACCES`、`ClassNotFoundException: com.huawei.android.launcher`
  （厂商适配探测）
- `JSONException: End of input…` / `Value {} of type JSONObject cannot be converted…`（访客 App 自身容错）
- `io preload: installing path hooks in pid …`（功能输出；历史上的 `open: openat …` 打印能力已移除）

---

## 7. 参考资料 / 环境

**参考源码树（本机）**
- `/media/micro/WorkSpace/rec`：AOSP Android 12 S（`art/runtime/jni/check_jni.cc`、
  `frameworks/base/core/java/android/app/IActivityManager.aidl`、`.../android/os/Parcel.java`）。
- `/media/micro/WorkSpace/VirtualBox`：另一套 VirtualApp 风格框架（com.fun.vbox），对比用。
- `.tmp/aosp/`：`check_jni.cc`、`check_jni16.cc`、`class_linker16.cc`、`art_method-inl16.h`、
  `art_method16.cc`、`proxy.cc`、`IActivityManager16.aidl`（Android 16 取自 android.googlesource.com）。
- `.tmp/` 其它：`termux-app/`（Termux 源码）、`guest/`（酷我安装包，加固壳，**不含 libostar.so**，运行时释放）、
  `bt_kuwo.txt`（2026-10-20 tombstone）、`sdk/`、`agp*/`、一堆 AOSP 单文件摘录。
- ⚠️ `.tmp/status.md` 属**另一个 dsh-mobile 项目**，与本仓库无关，**不要读**。

**设备（2026-11-01 实测可用）**
- `adb devices` → `3b06d9d6  device`；`Android 16 / API 36 / arm64-v8a`。
- 网络：`web_fetch`/`web_search` 常因策略失败（`non-public IP`），但 `curl` 可直接访问
  `android.googlesource.com`（`?format=TEXT` 返回 base64，需 `base64 -d`）。

**proguard / R8（`0.8.00` 起，全项目只有两份规则文件）**
- `gradle/consumer-rules.pro`（64 行）= **唯一框架规则**，经 **5 个**库模块（`Bcore`、`box-client`、
  `box-share`、`box-native`、`android-mirror`）的 `consumerProguardFiles` 打进各自 AAR，
  app release 再显式引用一次。keep 清单按「为什么」分组：插件 ABI（`share.plugins.**`/`lsplant.**`/`dexkit.**`；`hook.BinderProxy` 的 keep 已随该类删除）、
  JNI 锚点（`client.VMCore`）、按字符串拼类名（`client.stub.**`）、反射镜像（`mirror.**`）、android-mirror
  自己编译的 `android.{accounts,app,content,database,location,net,os}.**` 与 `com.android.internal.**`、
  框架 AIDL/实体（`server.**`/`entity.**`）、`hook.provider.**`。另有
  `-keepattributes *Annotation*,Signature,InnerClasses,EnclosingMethod`（Annotation 给 `RefMethod` 的
  `MethodParams` 判定、Signature 给 `BlackManager#getTClass()`）。
- `app/proguard-rules.pro`（8 行）：只放宿主 UI 规则 + `-dontwarn **`（大量「只在特定 ROM 才有」的类被反射/
  镜像访问，R8 的 Missing class 警告会中断构建）。
- `app/build.gradle`：debug `minifyEnabled false`（保留类名，插件可直接对 debug 包调试）；release
  `minifyEnabled true`（**全项目唯一开 R8 的地方**），`shrinkResources` 刻意没开。
- 已删：`Bcore/{,box-client,box-share,android-mirror}/consumer-rules.pro`、`Bcore/proguard-rules.pro`、
  `Bcore/android-mirror/proguard-rules.pro`。
- JNI 侧 `FindClass` 只有四处：`xin/micro/blackbox/client/VMCore`（`vmcore.c`）、`android/os/Build`
  （`hide/fake_build.c`）、`server/link/LinkNative` 与 `java/lang/String`（`Bcore/src/main/jni/bmlink.c`）。
- 框架自身**没有** `Class.forName("xin.micro...")`；唯三字符串类名在
  `Bcore/box-client/.../client/StubManifest.java:51,55,59`。
- `hook.proxies.**` **不需要**整包 keep：`HookManager.injectAll()` 全是 `new XxxStub()` 显式构造。

**仓库里两个容易误判的坑**
- 根 `.gitignore` 与 `Bcore/.gitignore` 的**第一行是 `@@ -0,0 +1,84 @@`**（一次 patch 应用残留的 diff 头被当成
  文件内容提交了）。它只会被当成一条无意义的忽略模式，不影响构建，**不用修**；但编辑这两个文件时别把这一行
  当分隔符删掉后顺手重构，改动越少越好。
- `Bcore/bin/` 是**被 `bin/` 规则忽略的旧源码副本**（里面还有早已不存在的 `pine-core` 模块和老版
  `consumer-rules.pro`）。`grep`/`glob` 很容易命中它，看到 `Bcore/bin/...` 的路径**一律当噪音忽略**，真源码在
  `Bcore/` 下的同名模块里。

**`docs/` 结构（2026-11-08 新增 `docs/struct/`，只交付文档、未编译/运行/测试）**
- `docs/struct/`：44 个 `.md`，7 个子目录 `00-overview/ 10-modules/ 20-java/ 30-native/ 40-plugins/
  50-guides/ 90-reference/` + 根 hub `README.md`。入口 `docs/struct/README.md`，总索引
  `docs/struct/90-reference/03-doc-index.md`（列全 44 篇 + 既有 doc/* + 分角色阅读路径）。
- `docs/doc/`：8 篇早期设计文档（`AboutLaunchApk.md`、`AboutLaunchApk2.md`、`Hooks_About.md`、
  `Hooks_AboutBinder.md`、`plugin_ai.md`、`proxyX-readme.md`、`README_UESLESS.md`、
  `Server_manager-readme.md`）。`0.9.4` 由根目录 `doc/` 移到这里（**根目录现在没有 `doc/`**）。
- `docs/link.md`（link 架构/协议/排查）、`docs/new-struct.md`（`0.9.4` 新增的结构说明）。
- 全仓 `find docs -name '*.md' | wc -l` = **54**。

**本文件已按源码核对、与旧记录不符之处（旧 brief / 旧版本本文件的错误结论）**

| 旧说法 | 实际（HEAD `4a759b6`） |
|---|---|
| HEAD 是 `6014a55 0.8.21` | `4a759b6 0.9.5-W` |
| crc 已启用 | `preload.c:91` 仍是注释，**默认不注册** |
| `0.8.10` 把 inline 改回 `kNone`（= 当前配置） | 现为 `kDobby`(:19) + `kBytehook`(:27)，`0.8.10` 之后又改过三次；有效行为仍是 PLT 优先（§4.2.1） |
| `hook/proxies/` 一级目录 48 个 | **50** 个（另有 1 个 `proxy-readme.md` 文件） |
| `box-share/.../aidl/` 26 个 `.aidl` | 26 个 `.aidl`（+`readme.md` 共 27 个文件） |
| `ServiceManager` put 全部服务 | 只有 **8** 条（ACTIVITY/JOB/PACKAGE/STORAGE/USER/LOCATION/NOTIFICATION/LINK） |
| `ClientMain.init()` 调 `Loader.hookLog()` | 无此调用；`arthook/Loader.java`（lsplant 示例）已在 task-2 清理中删除，`init()` 只有 4 行有效调用 |
| `BlackBoxCore` 的 `DaemonService.start` 在 Main 分支内 | `:175` 对**所有进程**调，`:209` 再调一次 |
| `NotificationManagerStub` 的 `FixedResultHook` 在 `base/` 独立文件 | 内嵌于 `NotificationManagerStub.java:894` |
| `docs/` 下有 `doc/` 目录 | 根目录无 `doc/`，有 `docs/doc/` |
| `PluginManager` 行号 :281/:390 | `importPlugin`:138、`expectedId.equals`:399、`isValidId`:506 |
| `HookManager` 行号 :99/:287 | `init()`:102、`injectAll()`:310、`checkEnv`:298 |

**行号漂移是常态**：上面所有 `文件:行号` 都按当前 HEAD 核对过，但改代码后会立刻过期 —— 优先用 grep 定位符号，
不要盲信行号。

---

## 8. 变更记录（一行一版；细节看对应正文节与 commit）

| 版本 | commit | 内容 |
|---|---|---|
| 本版（待发） | — | **修 Xposed 模块 native 库加载到历史共享目录 + 同尺寸不重解压**：日志（13:39:37）里模块 `System.loadLibrary("plugin")` 从 `plugin-data/xposed/lib/arm64-v8a/libplugin.so`（旧布局共享目录）加载，而不是当前布局的 `lib/<moduleId>/libplugin.so`；旧共享目录里的同名 so 或同尺寸旧文件会让新模块 Java 配旧 native（可在模块混淆 native 里固定偏移崩）。`XposedModuleLoader` 的 `nativePath` 去掉 `<root>/lib` 只留 `nativeDir`；解压跳过条件由大小相等改为大小+CRC32 相等（`extractedMatches`）。设备上若仍跑旧版 plugin-xposed，需要重新构建安装插件。 |
| 本版（待发） | — | **修 non-Java exec 子进程 preload 的 SIGSEGV（hide 装 PLT hook 早于 lsplt 的 C++ 静态构造）**：`vm_preload_init` 在 `.init_array` 中段执行，先于 `lsplt.cc` 的 `_GLOBAL__sub_I_lsplt.cc`，`box_hide_install_map_hider → lsplt::RegisterHook` 拿到未构造的 `std::list` 零值对象，`emplace_back` 写 sentinel 时 `fault addr 0x8`（`sh`/`which` 等子进程全崩）。`lsplt/lsplt.cc` 的 `hook_mutex` / `register_info` / `hook_info` 改为函数内静态（首次使用构造），`kPageSize` 改为函数内 `getpagesize()`；`preload.c` 的构造器加注释写明该约束。详见 §4.1 |
| 0.10.9（待发） | — | **native io/exec 加固**：`exec_env.c` 的 `final_env` 追加条目逐条检查 511 槽容量（修非 inject 分支 `final_env[512]` 越界写）；`io` 的路径映射/filter 入口保存并恢复 `errno`；`box_io_apply_redirect` 的 `box_buf` OOM 时退回原路径而非空串；`box_io_fallback_realpath` 空路径返回 ENOENT；`hooks_temp` 超长模板跳过 commit/映射；`build_argv` 不再在 `argv[0]==NULL` 时读 `argv[1]`；`trace_exec_failure` 修复 CAS 失败时的 fd 泄漏；去掉/合并 3 份 `PATH_MAX` 静态 TLS（每线程约 -16KB）；`box_util_pread_exact` 遇 EINTR 重试。详见 §5.7R |
| 0.10.11（待发） | — | **native io/exec 二次加固**：新增 `box_io_configure_redirect()` 整组原子提交（`link_client.c::apply_remote_config` 不再逐个 setter 发布半成品快照，避免并发 hook 把宿主 `/data/data/<host>` 映射进虚拟树）；`hooks_cwd`/`hooks_link` 的临时路径改用 `PathArena` 槽（`box_io_reverse_redirect_buf`/`box_io_scratch_path_slot`，再省约 12KB/线程静态 TLS）；`path_util.c` 去掉 vfork 路径里的 `snprintf`；`hooks_exec.c` 失败轨迹改裸 `SYS_getpid`/`SYS_write`；`exec_util.c`/`exec_shim.c` 的读取与写入遇 EINTR 重试。详见 §5.7R |
| 0.10.12（待发） | — | **SIGBUS 根因修复 + 调试 API**：`ControlApiReceiver` 新增 `launch_app/exit_app/exit_all/list_apps/tap/key/screenshot/dump_ui/state/wake/lock_overlay`（`DebugInputBridge` 在访客进程转发，`exit_app` 走 `LinkRepository.quit(pid)` 按包名+parentVpid 收子孙）；修 `hook/hook.h` 因 enum 不能用于 `#if` 导致后端配置全部失效（改 `#define`，当前 DOBBY+BYTEHOOK；LSPLT 启动 SIGSEGV 暂禁用）；**定位到游戏 libanogs.so 用裸 `rt_sigaction(SIGBUS)` 写入未初始化 handler，导致下一次 SIGBUS 跳垃圾地址 PC 对齐死亡**；在 `preload.c` 预加载构造函数安装 SIGSYS+seccomp 过滤器，只拦 libc/linker64 之外的裸 `rt_sigaction(SIGBUS)` 写并模拟成功，Unity/WebView/ART/debuggerd 的合法 handler 调用不受影响；修 `BProcessManager` exit-info 的 processName 陈旧匹配兜底。 |

| 0.10.0-pre5（待发） | — | **修 `AidlParcelCodec` 的 `Map<K,V>` 与 `CharSequence` 线上格式**：`notifyDexLoad` 的 `Map<String,String>` 以前按 `Parcel#readHashMap` 解（AIDL 泛型 Map 实为「长度 + `writeString(key)` + 按 V 声明类型编码 value」），`enqueueTextToast` 等 CharSequence 参数/返回值以前按 `writeString/readString` 处理（实为 presence + `TextUtils.writeToParcel` / `CHAR_SEQUENCE_CREATOR`）→ 日志里反复 `AidlParcelCodec: cannot decode args of ... fallback to forward`。新增 `readMap/writeMap/writeValue/writeListUntyped` 与 CharSequence 编解码分支（§3.4、§4.10 第 25 条）。同时修 `ShortcutManagerStub` / `WindowSessionStub` 用 `interfaceClass.getMethod(name)`（零参变参）找带参 AIDL 方法必然失败、hook 静默不登记的回归，改 `findMethod(Class, String)` 遍历匹配；**回退了 0.9.7 的 `/data/app/~~*/oat` 真实路径放行**（`PathRedirect.isRealOatPath` / `redirect_map.c::is_real_oat_path` 删除）：它会让客户应用的 Dex cookie[0] 从 0 变成 `OatFile*`，导致 `com.calvin.sigcheck` 这类按旧布局解析 cookie 的 native 校验空指针（0x71）；详见 §4.3.1 / §5.2 ；**整理 `box-client` 源码**（task-2）：① 新增 `NativeCalls.callUnchecked`，替换 17 处重复的 `try { call } catch(RuntimeException/Error/Throwable)` 包装（其中 4 处是 `callReal` 私有 helper 的 body，随后 helper 删除、调用点内联）；② 提取共享 hook 到 `hook/proxies/`：`ConstantHook`（13 个 stub 原样重复的内部类）、`ReplaceLastPkgHook`（3）、`ReplaceCallingPkgHook`（4，多收 `PermissionManagerStub`）、`ReplaceFirstPkgHook`（3，callQuietly+恒截断，多收 `AppOpsManagerStub`）、`ReplacePkgHook`（4：ISub/PhoneSubInfo 的 FIRST/LAST + Mms/Telecom 的 FIRST，ThreadLocal 截断语义不变）；③ 新增 `hook/HookUtils`：`findMethod` 收口 8 处 `find/findMethod`，另收 `isVirtualPackage` / `firstComponent` / `lastString` / `resolveDescriptor`（原在 6 个 Stub 各一份）；④ 删除 `arthook/Loader.java`（lsplant 示例、无调用方），`QQHacker` 注释同步去掉 `{@link Loader}`；⑤ 删死代码：`ActivityLifecycleDelegate.toToken`、`AppInstrumentation.isOrientationLandscape`、`FileProviderHandler.convertFileUri`、`MethodParameterUtils.getParamsIndex/getAllInterface(s)`、`VirtualIdentity.androidIdFloat`、`NativeBinderRegistry.Interface.getInterfaceClass`；`VirtualRuntime` 只留 `setupRuntime(String)`（去掉 `appInfo` 参数与未用的 getter/crash/exit/is64bit/isArt，`BClient` 两处调用同步）；⑥ 清 `HookManager` 62 个迁移后残留 import 与其余 10 余个未用 import |
| 0.10.0-pre2+（待发） | — | **全量迁到 native binder 拦截（dynamic proxy 路线整体删除）**：62 个服务 stub 全部 `public static void register()` → `NativeBinderInterceptors.install()` 登记、`HookManager` 只留 6 个非 binder 注入器、`NativeCalls` ask-real、`AidlParcelCodec` 支持 `AttributionSource` 与 `out/inout` 方向表（并统一带 `PARCELABLE_WRITE_RETURN_VALUE`）、registry 容量 64→128；删除 `BinderInvocationStub`/`ClassInvocationStub`/`InvocationBridgeBinder`/`MethodHook`/`BinderProxy`/`hook/base/**`/`OsStub`/`WindowManagerStub`/`VContentProvider`/`ServiceConnectionDelegate`/`IServiceConnectionBaklava`+`O`/`ON_PREPARE_PROXY`；`ServiceConnectionStubX` 改真实 `IServiceConnection.Stub` 子类；`ContentProviderStub`/`SettingsProviderStub` 改静态 `wrap` + 真实 Binder 外壳；`consumer-rules.pro` 删 BinderProxy keep、加 `BinderMethodHook` 子类 keep。验证仅 javac/clang 静态语法检查。 |
| 0.9.35-W（待发） | — | **新增 `jni/binder/`：在 native 拦 `IPCThreadState::transact` 做框架 AIDL 拦截，取代 `java.lang.reflect.Proxy`**（稳定性驱动的重构）。`BinderInvocationStub` 把 reflect.Proxy 塞进 `ServiceManager.sCache`，只要有一段 native 代码通过 JNI 回调那个 proxy，CheckJNI 就因 proxy 的 `GetDexCache()` 与接口方法 `dex_method_index` 不同源而 abort，**Java 层无解**。新路线把拦截点挪到 `IPCThreadState::transact`（`_ZN7android14IPCThreadState8transactEijRKNS_6ParcelEPS1_j`，Android 8→16 修饰名未变）：它在 `BpBinder::transact` 之下、`writeTransactionData` 之上，请求还没进驱动，就地解参数 → 跑 Java hook → 写好 reply 并返回 `NO_ERROR`，与「真的往返了一趟内核」等价，因此不需要「谁是真正的 IBinder」，既不碰 proxy 也不改 `sCache`。文件：`binder_parcel.{h,c}`（**纯字节**解析 AIDL 信封 `strictModePolicy\|workSourceUid\|'SYST'/'VNDR'\|String16 描述符`，绝不用 `readInt32`/`readString16` —— 会推进 `mDataPos` 而 `writeTransactionData` 送的长度是 `max(mDataSize,mDataPos)`）、`binder_registry.c`（定长静态表，读无锁）、`binder_java.c`（`Parcel.obtain(long)` 复用真实 `Parcel*`，不能用 unmarshall：它不重建 object 表）、`binder_hook.c`（replacement + `_Thread_local` 同接口重入闸门 + 空 Parcel 直通）、`binder_api.c`。CMake 上**刻意不进 `VM_C_SOURCE_DIRS`**（`binder_java.c` include `<jni.h>`，不能进被 `LD_PRELOAD` 到无 ART 子进程的 `libvmpreload.so`），单独 GLOB 只挂 `vmcore`。Java 侧 `NativeBinderInterceptor` / `NativeBinderRegistry` / `hook/binder/NativeBinderInterceptors`，`AidlParcelCodec` 原样复用；`HookManager.init()` 第一行装它。已迁移 `IDeviceIdentifiersPolicyService`（`DeviceIdentifiersPolicyStub` 已删）。`vmcore.c` native 4→7。能力边界：只能截断型 hook、只对已 attach ART 的线程生效。详见 §4.10 / §5.1 / `docs/struct/30-native/10-binder-interception.md` |
| 0.9.36（待发） | — | **`IPackageManager` 整套迁到 native binder 拦截**（承接 0.9.35-W）。新增 `client/hook/proxies/pm/PackageManagerStub`（类名沿用旧 `PackageManagerStub`，原 `LitePackageManagerStub` 迁来）：登记 `"android.content.pm.IPackageManager"`，把原 `LitePackageManagerStub` 的约 64 个 hook 全量搬过来（查询 / 拒绝默认值 / 包名-uid 改写 / 列表合并 / 签名五族）。**关键点**：native 未认领时转发送的是调用方原始 Parcel，Java 侧 `Object[]` 只是解码副本，改它不生效 —— 所以 `ReplaceBinderHooks.ReplaceFirstPkg` 那族改成 `ReplaceFirstPkgHook`（带改写后的参数自己调真实 PMS）；而「先取真实结果再合并」靠 `binder_hook.c` 的**重入闸门**（同描述符已在本线程处理中时嵌套 `transact` 直通系统服务）在 `beforeHook` 里实现，**不需要 afterHook**，列表合并 / `getAllPackages` / `queryIntent*` 全部据此改写。新增 `mirror.android.content.pm.IPackageManager`（`TYPE` + `Stub.asInterface`，后者就是 ask-real 入口）。**删除**：`LitePackageManagerStub`、`BinderInvocationStubX`（其唯一用户就是前者）、`base/ReplaceBinderHooks`、`base/ResultBinderHook`、空的 `PackageManagerStub` 壳；`HookManager` 去掉 PM 的 `addInjector`。注入链整段消失：不再改 `ActivityThread.sPackageManager` / `ContextImpl.mPackageManager` / `ApplicationPackageManager#mPM` / `ServiceManager.sCache`。`AidlParcelCodec` 补 `Map` 参数解码（`notifyDexLoad`；当时按 `writeMap` 写的，后来发现泛型 Map 实为「长度 + writeString(key) + 按 V 声明类型编码 value」，已在 `0.10.0-pre5` 修正，见 §3.4）。`SearchManagerStub` 改用 `ServiceManager` 现取真实 PM，并先用 `BPackageManager.isInstalled` 判虚拟包（否则嵌套 `getActivityInfo` 会被 `ComponentInfoHook` 接住、答案反转）。`NativeBinderInterceptors.install()` 与 `NativePackageManagerHooks.register()` 都加兜底 catch：它们在 `HookManager.init()` 最早处、`injectAll` 的 try 之外，抛出去会让整轮注入一个 stub 都不装。详见 §4.10 / `docs/struct/30-native/10-binder-interception.md` |
| 0.9.33-W（待发） | — | **修访客冷启动长空窗（`guest apk` → `MultiDex: Installing application` 从 18ms 退化到 8~20s，随后宿主 `launch timed out` + SIG 9）**：四处都是「新版把老版的默认值/时机改了」的行为回归，全部与 Java 侧互等无关。①`syscall/syscall.h` 的 `BOX_SYSCALL_ALL_EXECUTIVE_MEM_HOOK` **1 → 0**：老版 `0.7.86` 对应运行期 `all_executive_mem_syscall_hook{false}`，C 化时被改成编译期无条件打开；打开时每次 `mprotect(+X)` 都跑 `scan_before_exec_grant()`（两遍全量 `/proc/self/maps` + 64KB 分块 `process_vm_readv` + 逐 4 字节扫 svc），而观察回调 `observe_syscall_site()` 是空壳、扫出来的站点全部丢弃；它还会让 `load_tracking_needed()` 恒真 → 每次 dlopen 都改写调用方（应用 SO）的返回点字节。②`box_syscall_preload_init()` 里「补扫已加载的访客 SO」**移出 preload 构造线程**（新增 `late_scan_thread` + `pthread_create`/`detach`）：那是宿主 `ProviderCall.callSafely(..., "_VM_|_init_process_", ...)` 正在同步等待的线程，而新版真的逐库扫 + 每站点 `DobbyInstrument`（老版同名函数只打一行 `scanning them at preload is not implemented` 就 return）。③`on_load_return()` 不再同步 `scan_after_load()`，改为 `enqueue_scan()` 交给后台 worker —— 这一步的调用者是访客启动主线程（`System.loadLibrary` / `android_dlopen_ext` 的返回点），同步扫描等于把「逐库 maps 解析 + 分块读内存 + 每站点 DobbyInstrument」全叠在启动路径上；`0.7.86` 真机日志就是后台形态（每条 `is mapped, scanning it now` / `-> N svc site(s)` 都在后台 TID 上，加载线程只打一条 `deferring the scan to the background worker`）。`dispatch_library_load_observers()` 仍保持同步（crc 插桩 / LSPlt 重提交靠那个时间窗）。④`io/redirect.c` 的三处入口（`apply_redirect_into` / `apply_redirect_buf` / `redirect_at_path_buf`）都加「已在虚拟根里就直接返回」短路，且**放在占路径槽之前**：`BOX_HOOK_PLT_SCOPE_ALL` 下 bytehook 连 libc 自己 GOT 都改，`stat → libc stat → hooked_stat → libc stat → …` 多层串联，每层都重复映射并吃槽位；短路后重入帧一槽都不占（所以槽数仍是 8，不加大 —— bionic 静态 TLS 从线程栈切，加槽是在烧 §5.5 的栈预算）。⑤`hooked_realpath` 去掉 `box_buf_t`（堆分配）改 `_Thread_local` 定长缓冲：在 hook 里 malloc 会拖住 ART 的 GC/uffd 线程。另在 `BClient.handleBindApplication` 加**分步耗时日志**（`bind step <阶段>: <N>ms` + 末尾 `bind finished in <N>ms`）：下一次真机日志即可定位这 8~20s 落在哪一步。详见 §4.3 / §4.5 |
| 0.9.34-W（待发） | — | **plugin-xposed 补齐 `android.content.res.*` 资源 API**：模块按 api82 引用 `XModuleResources`/`XResources`/`XResForwarder`/`AndroidAppHelper`，这些类不在 boot classpath，模块父加载器不放行就 `NoClassDefFoundError` 导致整个 handleLoadPackage 失败（真机 VHax：hook 数为 0）。新增这 4 个类（`XResources` 为部分实现：替换表 + 12 个取资源方法 + `getFakeResId`/`addResource`/`DrawableLoader`/`DimensionReplacement`；`setSystemWideReplacement` 空实现、`hookLayout` 未实现），`XposedFrameworkParentLoader` 白名单改为支持**精确类名**（`isFrameworkClass` 区分 `.` 结尾的包前缀与精确类名），`handleInitPackageResources` 改为真正调用（`resparam.res` 恒 null），`currentApplication` 由 `ClientEntry` 在 `AFTER_APPLICATION_CREATE` 注入。详见 §3.7 |
| 0.9.33-W（待发） | — | **把 xDL 真正铺到 JNI native 全链路**（0.9.31 只是引入了 vendored 库 + 桥接层，业务模块仍全是 `dlopen`/`dlsym`/`dladdr`/`dl_iterate_phdr`）：①桥接层新增按意图分层的入口 —— `box_xdl_system_handle` / `box_xdl_is_system_library` / `box_xdl_system_sym`（**libc → libdl**，因为 API 24 之前 `dlopen`/`dl_iterate_phdr`/`android_dlopen_ext` 全部由 `libdl.so` 导出，已验证 NDK stub）/ `box_xdl_linker_sym`（`__loader_dl_iterate_phdr` 等，先 `.dynsym` 后 `.symtab`）/ `box_xdl_probe_loadable`（`XDL_TRY_FORCE_LOAD` 诊断）/ `box_xdl_library_info` / `box_xdl_main_executable`；②**9 个模块换掉直接调用**：`hook/libc_hook.c`（安装器的 `dlopen`+`dlsym` → 缓存句柄 + `box_xdl_sym_export`，外加系统集合回退；`hook.h` 的 `box_hook_installer_t` 加 `system_library` 字段）、`hook/backend-dobby.c`（符号边界判据 `dladdr` → `box_xdl_address_info`，能看见 hidden 符号）、`hook/backend-shadowhook.c`（探测库 `dlopen` → `box_xdl_probe_loadable`）、`hide/phdr_hider.c`（`dlsym`/`dlopen` 保底链 → `box_xdl_linker_sym`/`box_xdl_system_sym`；「回调是否属于框架」从 `dladdr`+目录前缀改成**安装时算好的地址区间**，顺带消灭 `xdl_addr` 内部枚举回到本 hook 的重入）、`hide/hide_init.c` + `exec/hooks_exec.c`（`dladdr` → `box_xdl_address_info`，LD_PRELOAD 注入库的符号不在 `.dynsym` 时 `dladdr` 会返回 0）、`syscall/mprotect.c` + `syscall/syscall_hook.c`（`dlsym(RTLD_DEFAULT)` → `box_xdl_system_sym`）、`syscall/syscall_scan.c`（`dl_iterate_phdr` → `box_xdl_iterate` + `XDL_FULL_PATHNAME`；主可执行映像改走 `box_xdl_main_executable`，删掉 `main_phdr_callback`）、`crc/crc_image.c`（两处 `dl_iterate_phdr` → `box_xdl_iterate`，**必须带 `XDL_FULL_PATHNAME`** 否则 `collect_module` 的 `dlpi_name[0]=='/'` 判据让索引为空）、`lsplant/lsplant-helper.cpp`（`FindInLinker` 的 `dl_iterate_phdr`+`LinkerCallback` → `box_xdl_open` + `box_xdl_library_info`，删掉 `FindSlice`）。③`box_xdl_address_info` 加**静态互斥锁**（不用 `pthread_once`，fork 安全）：xDL 的 `xdl_addr` 缓存链表是无锁的，并发写会坏。④文档 `docs/struct/30-native/09-xdl.md` 补「三类查找入口怎么选」「`dl_iterate_phdr` 两个坑」「`dli_fbase` 是 load bias 不是 ELF 头」与排查表。详见 §4.0a |
| 0.9.32-W（待发） | — | **native 引入 xDL**（`Bcore/box-native/xDL`，MIT 2.4.0 vendored，编成 STATIC `box_xdl` 链进 `vmpreload`+`vmcore`）+ 桥接层 `common/xdl-bridge.c`：`dlopen`/`dlsym`/`dl_iterate_phdr` 的**唯一入口**（`box_xdl_*`），解决「APEX 里的库被 linker 命名空间拒绝」与「hidden 符号不在 `.dynsym`、`.symtab` 只在磁盘文件里」两条真机限制。查找顺序固定「先 `.dynsym` 后 `.symtab`/`.gnu_debugdata`」；`xdl_addr` 的 cache 参数不能传 NULL；`xdl_close` 返回 linker handle 不是 NULL；`xdl_lzma.c` 运行期取系统 liblzma，无需链接 xz。`plugin-xposed` 的 `check_jni.c` 随之改为 `xdl_open`+`xdl_sym`/`xdl_dsym`，删掉手写的 maps/PT_DYNAMIC/符号表解析（插件有独立命名空间，xDL 必须编进 `libxposed.so` 自己）。详见 §4.0a 与 `docs/struct/30-native/09-xdl.md` |
| 0.9.31-W（待发） | — | **修 plugin-xposed 加载 Xposed 模块时访客进程 SIGABRT**（`a.txt`：`JNI DETECTED ERROR ... the return type of CallVoidMethodV does not match java.lang.Throwable java.lang.Throwable.initCause(...)`，`from void dev.debugger.VHax.XposedInit.handleLoadPackage(...)` → `Fatal signal 6`，栈顶 `libart CheckJNI::CallMethodV` / `CheckMethodAndSig`）：根因是宿主 debuggable → AMS 给进程加 `Zygote.DEBUG_ENABLE_CHECKJNI` → 访客带 `-Xcheck:jni`，模块 native 代码不是 CheckJNI-clean 就当场 abort（Java 侧 catch 不到）。新增 `plugins/plugin-xposed/src/main/cpp/check_jni.c`（`libxposed.so`，插件唯一 native 库）+ `CheckJniSupport`：读 `/apex/.../libart.so` **文件**、按 section header 查 `.symtab`（`.dynsym` → `.gnu_debugdata` 依次兜底）拿到 `art::JavaVMExt::SetCheckJniEnabled(false)` 覆盖所有线程（兜底 `art::GetJniNativeInterface()` 换当前线程函数表），在 `ClientEntry.onLoad` 里、任何模块入口之前执行。**符号解析踩了三轮**：`dlopen("libart.so")` 被 classloader-namespace 拒绝（`library "libart.so" not found`）；解析内存 `.dynsym` 也不含 hidden 的 ART 内部符号（`.symtab` 只在磁盘文件里，内存里没映射）。为此插件新增 native（链 `xz::liblzma.so` prefab 以解 `.gnu_debugdata`），`boxplugin.json` versionCode → 2。详见 §3.7 |
| 本版（待发） | — | **修 fdsan 陈旧属主 tag 导致的 `failed to exchange ownership of file descriptor` abort**（`Rendering Pool` 线程，栈顶落在 libbase `unique_fd_impl::reset` / `unwindstack::Maps::Parse`，与真实写坏表处无关）：`common/syscall_util.c` 新增 weak 引用的 `android_fdsan_*` 三件套 + `fdsan_owner_tag` / `fdsan_forget_owner`，`sys_close` 改为先查属主 tag 再 `close_with_tag`；`sys_open`/`sys_openat` 成功后清掉新 fd 的陈旧 tag；新增 `sys_dup2`（清 new_fd 的 tag 再 `__NR_dup3`）替换 `io/hooks_open.c` 的 `dup2` 与 `crc/crc_snapshot.c` 的裸 `__NR_dup3`；`hide/map_hider.c`、`crc/crc_memread.c` 的 `hooked_close` 先 `sys_fd_forget_owner(fd)` 再转交原函数；`crc/crc_image.c` 的 `raw_close` 改走 `sys_close`；`syscall/syscall_scan.c` 的裸 `SYS_close` 同样替换。顺带修 `crc_snapshot.c::refresh_memfd_locked` 把 `dup3` 成功返回值当失败的判断（`!= 0` → `!= stable_fd`）。详见 §5.7Q |
| 0.9.14-W（待发） | — | **修 lsplant `UnHook` 在 debug 构建下的 SIGSEGV**：AAR 是模块化后的构建产物、已含 `05289b5` 但缺 `06bd341`（maven/tag 顶到 v6.4，无修复版可升）→ 新增 `jni/lsplant/lsplant-unhook-guard.{h,cpp}`，靠「`Executable#artMethod` 与 `mirror::Executable::art_method_` 同一块存储」在 UnHook 前把 backup 的 artMethod 临时指向 target、之后还原，等价于上游修复；只在 opaque JNI id 下生效，指针模式短路。详见 §5.7N。**同版另一块 —— 修启动期反复弹「BlackBox64 没有响应」**：ANR 对象是访客进程（唯一一次 SIGQUIT 落在访客主线程），根因是 `exec` 时 link socket 随 `SOCK_CLOEXEC` 关闭、`onLinkClientGone` 把还活着的进程的子孙记录摘掉 → 新镜像上报的父 vpid 正是刚被摘掉的那个号（`BOX_VPID` 由上一代镜像按自己的 vpid 写入）→ 注册被拒、退避重试、白等 3s bootstrap 超时，每个 `sh` 子进程固定 3.07s、严格串行地把启动主线程拖到被系统判无响应；改为「连接断开 ≠ 进程退出」，`onLinkClientGone` 先读 `/proc/<pid>/stat` 状态位（`Z`/`X` 算死）、活着就留记录，`createChildProcess` 里同 pid 且父号对得上时复用原记录，真退出后由 `sweepDeadChildRecordsLocked()` 顺手收。详见 §5.7O |
| 0.9.10-W（待发） | — | **新增 LSPlt 作为第二个 PLT/GOT 后端**（`PltFramework::kLsplt`，`hook/lsplt/lsplt_backend.{h,cpp}`）：按 `(dev, inode)` 定位 ELF、`RegisterHook` + `CommitHook()` 两段式；LSPlt 没有 dl-init 监视，靠 `syscall_hook::register_library_load_observer()` 在每次 so 加载后重提交（`syscall_hook.c` 的门控从「有 svc 消费者」放宽成 `load_tracking_needed()`）。依赖 `org.lsposed.lsplt:lsplt:2.1`（AAR 只有 prefab、无 `jni/`，不需要 pickFirsts）。同版还包含：`hook_backend.c` 的 `install()` 扁平化重写（返回 `bool`、删除 `InstallResult`）、`g_inline_patched` 换成 `g_entries` + `EntryMark`、**修 `shadowhook_init failed: 12`**（`preload_probe_library()` 提前 dlopen 探测库会让 `constructors_called != 0`，`sh_linker_init()` 的 load_bias 扫描必然失败；0.9.2 引入、本版删除，只在 init 失败后当作诊断用）。详见 §4.2.1 / §5.7H |
| 0.9.7-W（待发） | — | **访客 AOT/vdex 复用**：路径重定向放行 `/data/app/~~<hash>/<包名>-<后缀>/oat` 整层（`PathRedirect.isRealOatPath` + `redirect_map.c::is_real_oat_path`，两侧同步），让 ART 能打开系统安装期已有的 `base.odex|.vdex`，而不是退化成解释执行 APK 内 dex。实测已确认产物被 mmap（`r--p base.odex` + `rw-p base.vdex`），但**双 debuggable 闸门**（宿主 debug 包 → ART 忽略 AOT；访客 APK 带 `FLAG_DEBUGGABLE` → PMS 只给 `verify`）导致拿不到编译代码，**release 包 + 非 debuggable 访客才测得出收益**。新增诊断 `GuestOatProbe`（按文件名 stat，不能用 `listFiles()`：oat 目录是 0751）。详见 §4.3.1；**同版另一大块 —— 插件 ABI v2 + Xposed 插件化**：①插件 ABI 从 `box-client/.../client/plugins/` 搬到 `box-share/.../share/plugins/`（`box-client` 不可能被 `box-share` 反向依赖），入口签名改 `boolean onLoad(PluginApi api)`，`boxplugin.json` 的 `mainClass` 拆成 `clientEntryClass`/`mainEntryClass`/`serviceEntryClass`（可空、至少一个），`API_VERSION` 1→2；②加载点从 `ClientMain.init()` 下移到 `ProcessCore.init(Context)`，按 `ProcessType` 分流（Main 同步+加载、Server 直接加载、BAppClient 延迟到第一次 `dispatchEvent`，因为 `ProcessCore.init` 早于 `VMCore.load()`）；③新增 `PluginEvent.BEFORE_APPLICATION_CREATE`（`LoadedApk.makeApplication` 之前，参数含访客 `ClassLoader` 与 `ApplicationInfo`），取代 `BClient` 里硬编码的 `XposedSupport.install(...)`；④新增 `PluginApi` / `PluginUiPage` / `PluginHost`，插件可在主进程 `registerUi(...)` 注册纯代码界面，宿主用通用 `PluginUiActivity` 承载；⑤**`Bcore/box-xposed` 整模块改为插件 `plugins/plugin-xposed`**（包名 `com.blackbox.plugin.xposed`，`de.robv.android.xposed.*` 不变），目录 `cache/xposed/` → `cache/plugin-data/xposed/` 并自动迁移，`app` 的 `XposedManagerActivity`/`XposedModuleAdapter`/`item_xposed_module.xml`/`menu_main.xml:main_xposed`/`strings.xml:xposed_*` 全删，`gradle/consumer-rules.pro` 删掉 xposed keep 段。详见 §3.6/§3.7 |
| 0.9.6-W（插件） | — | **plugin-boxdebug 三项升级**（`boxplugin.json` versionCode → 5）：①**同一时刻只有一个 Debug** —— 访客多进程时用文件注册表（`core/ProcessRegistry`，`plugin-data/boxdebug/peers/` 心跳 + `target.json`）选举唯一调试目标，多进程时 target 进程弹 `ProcessPickerSheet` 让用户手动选，其余进程待命；**不能用 `am.getRunningAppProcesses()`**（宿主 `ActivityManagerStub` 会改写）。②**javaHook 参数完整显示** —— `core/ArgsFormatter` 删掉 `Object?`，数组/集合/Map 递归展开、其他走 `toString()`，单参 4000 / 整条 12000 字符上限。③**收藏的类与方法跨启动保存** —— `Entry` 改用 `getPluginDataDir()`（`getPluginDir()` 升级即删，是丢收藏的根因），新增 `core/StoredMethod` + `Storage.KEY_METHODS`，Hook 成功即写「自动 Hook」、启动时 `ClassSearch.findMethod` 找回 `MethodData` 再挂。④**默认 Java 空间**（`Storage` 初值与 `load()` 缺省值都改 `SPACE_JAVA`）＋**收藏页行内按钮**（类行「搜索」→ 搜这个类，方法行「Hook」→ 直接挂 Hook，`FavoritesScreen.hookMethod`，反馈走 `host.showInfo`）＋**横屏工具栏移到左侧**（`DebugPanel.applyOrientation`，`onConfigurationChanged`/`onSizeChanged` 双触发）＋**搜索页「→ 方法搜索」**（`SearchScreen.methodMode` 在当前类里按方法名过滤）。详见 §5.12 / §5.13 |
| 0.9.6-W | 本版 | **Java 命名规范化**：①`native` 声明统一加 `native_` 前缀（21 个方法，同步改 C++ 的 `Java_*` 导出符号，`_` 在符号里编码为 `_1`）；②字段/局部变量/参数去掉 `m`/`s` 匈牙利前缀（463 个名字，`mFoo`→`foo`）；③标识符里的连续大写缩写折叠成小驼峰（`getVPid`→`getVpid`、`userID`→`userId`、`setVPID`→`setVpid`、`isMIUI`→`isMiui`；`V` 视为独立单词保持大写，`getVPackageName` 不动；外部 API `getJSONObject`/`randomUUID`/`serialVersionUID`/AIDL `I*` 接口名与大写下划线常量一律不改）。**`Bcore/android-mirror` 的 `m*` 字段名一个都不能改**（`RefClass`/`RefObject` 按字段名反射真机成员），业务侧对这些真机字段的 dot 访问（`mirror.android.wifi.WifiInfo.mBSSID`、`record.mTarget`）同样保留。顺带修掉 `bmlink.c` 的 `kLinkNativeClass` 陈旧包名（缺 `link/` 一层，会导致 `UnsatisfiedLinkError`） |
| 0.9.5-W | `4a759b6` | 进程身份与 link 协议 v4：`ClientConfig` 精简为 6 字段（删 `uid`/`baseVUid`/`token`）、新增 `parentVpid`（vapp 主进程 -1，子孙从 `CHILD_VPID_START` 独立池分配、只进 `pidsSelfLocked`、`onClientGone` 回收）、link 协议 v3→v4（`isChild` + 7 字段 `ClientInfo` + `ChildResolver`/`ClientGone`）、移除 `libvat_native` 针对性对抗（删 probes 桶、hide 掩码 8→7 位）、删掉全部 `BOX_IO_`/`BOX_VM_`/`BOX_HIDE_` 环境变量。详见 §4.7/§4.8/§5.7G |
| 0.9.4-W | `da3ea37` | 结构调整：`server/link/` 分包（`ILinkManager.aidl`/`BLinkManagerService`/`LinkNative`/`LinkEncapsulation`）、删 `GuestExitReport`、根 `doc/` → `docs/doc/`、新增 `docs/new-struct.md` |
| 0.9.3-W | `272b862` | 两大块。①**框架自有 so 名单收敛到 link service 统一下发**：新增 `config/framework_config.{h,cpp}`（**现名 `config/config.{h,cpp}`，`class box::Config`**；五份定长快照 + `publish`，消除 `self_libraries.h`/`hide_init`/`exec_shim`/Java `DEFAULT_HIDDEN_LIBRARIES` 四处硬编码），协议 2→3 加 `LibrarySets`/`BOX_LINK_SOCK_SET_LIBRARY_SETS=9`。②**`proxies/pm` 大维护**：新增 `hook/AidlParcelCodec`（修 presence int 错位）、`BinderMethodHook.returnsNullResult()`、`BinderInvocationStubX` 预热缓存、`LitePackageManagerStub` 重写、`LauncherAppsStub`/`ShortcutManagerStub`/`RoleManagerStub`/`WallpaperManagerStub`/`VibratorManagerStub` 补齐、`PackageManagerStub` 降级为空壳、新增 `BLinkManager`。详见 §4.7/§5.7I–M |
| 0.9.2 | `d46c51d` | 修 `shadowhook_init failed: 12`：`sh_linker_init()` 因 `libshadowhook_nothing.so` 不在访客搜索路径而失败 → 补进 `SHIM_LIBRARIES`/`HIDDEN_LIBRARIES`（其中「`shadowhook_prepare()` 预加载探测库」那半是错的，0.9.6 已删）。详见 §5.7H |
| 0.9.1 | `ac07cbd` | `Bcore/src/main/AndroidManifest.xml` 权限穷举：一次新增 2892 行 `<uses-permission>`（清单共 5519 行），按本机 `android-37.0/android.jar` 的 `Manifest$permission` 常量生成 |
| 0.9.0 | `e1dc7dc` | 新增 `Bcore/box-xposed`（Xposed API 82 自实现 + 模块加载器 + 配置 + 管理界面 `XposedManagerActivity`）。详见 §3.7 |
| 0.8.25 | `5a716fd` | 解开 `BProcessManager` 自锁（冷启动省 3 秒），新增 `ProcessRecord.initializing`。详见 §5.7G |
| 0.8.24 | `60b96b3` | 移除全部 `BOX_*` 环境变量与相关日志；删 `syscall/hooks/open.cpp`（252 行）；`hide_policy` 精简到只剩 `set_hide_features`（**该文件与整个 7 位掩码机制已在本次重构中删除，见 §4.9**）。详见 §4.5/§4.8 |
| 0.8.23 | `cdecea2` | link 提升为必须组件 + 只传 vpid 的引导协议（`vm_vpid.h`、`exec_env` 只下发 `BOX_VPID`/`LD_LIBRARY_PATH`/`LD_PRELOAD`）、`LinkManager`/`LinkNative`、`BProcessManager.createChildProcess` |
| 0.8.22 | `7305eb6` | `docs/struct/` 44 篇架构文档 + `docs/link.md` 更新 |
| 0.8.21+ | `33d1ee4` | hide 破坏性过强 → 抽策略层（7 位掩码、`set_hide_features`）、三项危险隐藏默认关闭、视图自检自动降级。（**策略层已在本次重构中整体删除，见 §4.9**）详见 §4.4 |
| 0.8.21 | `6014a55` | ①`getPackageInfo` 跨 binder NPE 修复（`shareComponentApplicationInfo` 共享同一 `ApplicationInfo` 实例，§5.7E）；②`BPackageManager.isInstalled` 加正/负缓存 + `invalidateInstalledCache()`；③`queryIntentServices` 补 long 版 |
| 0.8.20 | `6c05ef9` | ①native link 全量落地（`link_service`/`link_ancestry`/`link_client`/`link_socket`/`link_shm`/`link_registry`/`link_hidden`，socket 控制面 + 共享内存数据面，§4.7）；②`fork` 后子进程重建客户端状态（`on_fork_child`）；③crc 改「加载时同步插桩」（`register_library_load_observer`，§4.6）；④Dobby arm64 LDR 字面量 7 变体修复（§5.7D） |
| 0.8.19 | `b645f8d` | chore：删 `ClientMain` 里 8 行死代码、`DexKitCompat` 清理 |
| 0.8.18 | `d1681c3` | 结构调整：`hide_init.c`、`BClient`、`Loader`、`BlackBoxCore` |
| 0.8.17 | `f7bfc7f` | 新增 `PerfMonitor`（性能监测悬浮窗，`SYSTEM_ALERT_WINDOW`，只在主进程 `restorePerfMonitor` 恢复上次开关）；`MainActivity` 的「清理残留进程」循环加 `isDaemonProcess` 判定，**不再把 `:black` 守护进程一并 kill** |
| 0.8.16 | `8af4cf0` | 移除 Kotlin 依赖：删 `ext.kotlinVersion` 与 `Bcore`/`box-share`/`box-native`/`app` 四处 `kotlin-stdlib`；宿主自此无 stdlib，插件要写 `.kt` 必须自带（§2.1） |
| 0.8.15 | `dfa8b50` | 插件管理界面（`PluginAdapter`/`PluginManagerActivity`）+ `PluginManager` 增强；顺带把 `kPltFramework` 试成 `kNone`（`0.8.20` 已回退） |
| 0.8.14 | `1ee5748` | `NotificationManagerStub` 重写：Android 16 `getNotificationChannelGroupsWithoutChannels` 崩溃、三类守卫分流（`FixedResultHook`/`ReplaceCallingPkgMethodHook`）、`ParceledListSlice` 解包（§3.5） |
| 0.8.13 | `5bc17dc` | 构建提速：native PCH（`prefix.h`/`prefix_vmcore.h`）、Gradle 配置（§2.2）；`kInlineFramework` 由 `kNone` 改回 `kDobby` |
| 0.8.12 | `e34754e` | 插件目录重构：`examplePlugin/`→`plugins/plugin-kirito/`、`boxdebug/`→`plugins/plugin-boxdebug/`、新建 `plugin-example` 模板，三个 `build.gradle` 收拢到 `gradle/plugin-common.gradle`（§5.10） |
| 0.8.11 | `cad1ab5` | 注释压缩 + `InstallResult` 加 `duplicate`/`conflict`/`published`（从未实现，已于 0.8.25 删除，§5.3） |
| 0.8.10 | `6f692e0` | hook 后端改「PLT 优先、inline 只在 `force_inline` 与 PLT 腿失败时兜底」+ 停用 crc + 修冷启动 SIGSEGV |
| 0.8.9 | `cd8d66a` / `23e2ec5` | ①libc 页权限 rwxp 修复（`restore_code_pages_strict`，§5.7A）；②crc 升级为「磁盘侧为主」+ fd/路径身份层（§4.6）；③「所有文件访问」恒授予（§5.8） |
| 0.8.8 | `9afba2c` | 注释压缩 + 后端默认值试探（`kDobby` + `kNone`，已回滚） |
| 0.8.7 | `f87b56b` | hook 后端拆成三个独立实现（`hook_backend` 分发器 + `dobby/` + `shadowhook/` + `bytehook/`） |
| 0.8.6-W | `b97b8c0` | 首次引入 bytehook/dobby/shadowhook、io 诊断开关、exec 原子性修复 |
| 0.8.5-W | `8d7c603` | io 模块重构（`redirect.c` 511→269 行、抽 `redirect_map`、`hooks_exec` 安全化） |
| 0.8.4-W | `da0a91f` | io 二次加固 + 真实越界写修复 + svc 插桩改「按消费者选择」+ 大栈缓冲改 `thread_local`（§5.5） |
| 0.8.3-W | `1783807` | Java 侧收尾：`ActivityTaskManagerStub` 迁到 `ClassInvocationStub`+`InvocationBridgeBinder`、`parseParamsFromParcel` 错位修复（§5.1） |
| 0.8.2 | `b8e5011` | 删空 `TODO`；`libduckdetector.so` 移出 git 跟踪 |
| 0.8.1-W | `fa76a34` | crc 性能：镜像重建 250ms 节流、`ImageReader`、`copy_file_range`、跳板 16KB 批量读 |
| 0.8.00 | `0b7954c` | proguard 收拢到 `gradle/consumer-rules.pro` + app release 首开 R8；io 表 79→97；io 兜底全改裸 syscall |
| 0.7.99 | `be04734` | box-client 去死代码（注解式 hook 四件套）；`isBadEnv` 收敛；`BJobManager` 继承 `BlackManager` |
| 0.7.98 | `2c7b122` | crc：跳板改写不再依赖扫描时序、修 `patch_stub_page` 丢执行权限、`phdr_hider` 隐藏框架库 |
| 0.7.97 | `abcdbb1` | server 结构/并发修正：互为索引的表统一锁、单例 `static final`、`ParcelFileUtils` 收敛、`removePackageMonitor` 写成 `add` 的真 bug |
| 0.7.96 | `c325268` | execve 栈溢出修复（`ExecScratch` 全放 `.bss`）；`replaceBroadcastUserId` |
| 0.7.95 | `48a5dbe` | 删 syscall 模块全部诊断日志（只留 LOGE/异常 LOGW） |
| 0.7.94 | `d89ec25` | 修 `g_visitor` 从未被赋值（dlopen 触发的扫描全部静默失效） |
| 0.7.90–0.7.93-W | `1466bd4`…`bc590dd` | syscall 模块成型：`PatchGuard` 串行化、`is_library_linked` 就绪判据、`hooks/` 拆分、mprotect 按需安装、512 位位图运行期分派 |
| 0.7.87–0.7.89 | `170b5c5`…`cdda5ae` | io 重定向 Java 侧（`PathRedirect`）+ native io 雏形；裸 syscall `sys_close`/`sys_read`（修 vfork 子进程踩父堆） |
| 0.7.84–0.7.86 | `1222b8b`…`40003c6` | `InvocationBridgeBinder` + `ProviderCallBridge`（修 CheckJNI abort 与 Android 16 `IContentProvider$Stub` 缺失） |
| 0.7.66 | `bae7ce4` | libc hook 机制层搬到 `hook/`（`hook_once`/`hook_slot`/`hook/libc`，**这三个文件已并入 `hook/hook.h` / `hook/libc_hook.c`，见 §4.9**）；删 `fatal/` 模块 |
