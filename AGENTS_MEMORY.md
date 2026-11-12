# BlackBox 项目记忆（给 AI / 新会话）

> **先读本文件**，不要重新满仓库 grep 探索。这里只放「读代码看不出来、或要花很久才能挖到」的东西：
> 架构、硬规则、踩过的坑、根因、环境事实。
>
> **维护约定**
> - 每次修完系统级/框架级问题：改「§5 已知风险」，并在「§8 变更记录」加一行。
> - 本文件**是知识库，不是工作日志**：已解决问题的实现过程要压缩成规则或一句结论，
>   不要按时间顺序堆过程。文件已经在 1000 行量级，**加内容前先想能不能改旧行**：
>   同一事实只在最该放它的那一节写全，别处用 `§x` 引用，不要复述。
> - 行号以工作区 **2026-11-06，HEAD `cad1ab5 0.8.11 commet`** 为准；
>   改代码后行号会漂，定位不到时**按符号名 grep**（本文件里的行号只是省一次搜索的提示，
>   符号名才是真锚点）。

---

## 1. 项目是什么

Android **应用虚拟化 / 多开框架**（VirtualApp 风格，自研）。宿主包名 `xin.micro.blackboxa64`，
在宿主进程里 hook 系统服务 + 替换 `Instrumentation` / `ClassLoader` / `IBinder`，让访客 APK
（如 `cn.kuwo.player`、Termux、游戏）以「免安装」方式跑在宿主进程 / 子进程里。

- 语言：Java（少量 Kotlin）+ native C++20（Dobby inline hook / LSPlant / syscall 观察点）。
- 只支持 **arm64-v8a**，无 32 位。
- **代码库已深度定制，不要照搬 VirtualApp 原版结构。**

| 路径 | 内容 |
|---|---|
| `app/` | 宿主 App（UI、应用列表、设置、插件管理），namespace `xin.micro.blackboxa` |
| `Bcore/src/` | `BlackBoxCore` 入口 + `server/`（进程/包/Activity/广播/Job/账户/定位服务端）+ `main/jni/`（宿主 `libbmlink.so`：`bmlink.cpp` 与 `link/` 下 **service 专属** 的 `link_service.*` / `link_ancestry.*`，见 §4.7） |
| `Bcore/box-client/` | 客户端 hook 主体：`hook/`（框架 + `proxies/` 各系统服务 + `delegate/` + `fixer/`）、`provider/`、`env/`、`plugins/`、`stub/`、`managers/` |
| `Bcore/box-xposed/` | Xposed 支持：`config/`（`cache/xposed/config.json` 解析 + 原样读写 + 作用域匹配）、`loader/`（APK → DexClassLoader → 入口实例）、`manage/`（管理界面的列表/安装/开关/删除）、`hook/XposedHookEngine`（**唯一**用 LSPlant 的地方）、模块侧 `de.robv.android.xposed.*` API，见 §3.7 |
| `Bcore/box-share/` | `BEnvironmentX`、`PathRedirect`、实体类、server 共享接口、`utils`（`ProcessCore`、`BuildCompat`…） |
| `Bcore/box-native/` | native：`src/main/jni/{preload,hook,io,hide,syscall,crc,lsplant}` + `vmcore.cpp`；`jni/link/` 只放访客侧 + 两端共用的 link 源码（`link_client.*` / `link_hidden.*` / `link_protocol.h` / `link_wire.h` / `link_socket.*` / `link_shm.*` / `link_registry.*`），**service 侧不在这里** |
| `Bcore/android-mirror/` | `android.*` 隐藏 API 的反射镜像（`mirror.xxx` + `RefClass`/`RefMethod`/`Singleton`） |
| `Bcore/lib-lsplant/` | LSPlant 依赖封装（**仅供插件使用**） |
| `plugins/` | **全部插件源码**（每个子目录一个 Gradle 模块）：`plugin-kirito`（QQ 检测修补，含 native）、`plugin-boxdebug`（调试浮窗，纯 Java）、`plugin-example`（插件模板，含最小 native 示例） |
| `gradle/` | `consumer-rules.pro`（唯一 R8 规则）+ `package-plugin.gradle`（打插件 zip 的公共任务）+ `plugin-common.gradle`（**插件模块公共构建脚本**） |
| `doc/` | 设计文档：`Hooks_About.md`、`Hooks_AboutBinder.md`、`proxyX-readme.md`、`plugin_ai.md`、`Server_manager-readme.md`、`AboutLaunchApk{,2}.md`、`README_UESLESS.md` |
| `docs/` | 面向使用者的完整文档：`link.md`（native link service：架构、协议、身份解析、共享内存数据面、生命周期、下发能力、排查、已知限制） |
| `logs/` | 开发者手动抓的日志（`kuwo.log` 等，gitignored） |
| `.tmp/` | 临时查资料目录（gitignored，见 §7） |

模块真实依赖（`Bcore/module.md` 记的是**理想分层方向** `core<-client<-share`，其中部分标着「待实现」；
以 `build.gradle` 里的实际声明为准）：

```
app → Bcore, box-share, box-client
Bcore → android-mirror, box-share, box-client, box-native
box-client → android-mirror, box-share, box-native, box-xposed
box-xposed → box-share, box-native
box-share → android-mirror
plugin-* → box-client, box-native（compileOnly）
```

**插件模块的 Gradle 路径是平铺的**：源码在 `plugins/plugin-xxx/`，但 `settings.gradle` 用
`project(':plugin-xxx').projectDir = new File(settingsDir, 'plugins/plugin-xxx')` 重定向，
所以命令行永远是 `./gradlew :plugin-kirito:packagePlugin`，**不要**写 `:plugins:plugin-kirito`。
新增插件必须在 `settings.gradle` 里同时补 `include` 与 `projectDir` 两行（只写 `include` 会让
Gradle 去仓库根找 `plugin-xxx/` 目录并报 `project directory does not exist`）。

---

## 2. 构建 / 协作约束

- **AGENTS.md 硬约束：只交付代码，不编译、不运行、不跑测试。** 验证 = 静态检查
  （括号/引用/签名/编码/符号是否存在于 `libc.map.txt`）。日志由开发者手动编译运行后发回。
- 根 `build.gradle`：AGP `9.2.1`、`compileSdk 37`、`targetSdk 34`、`minSdk 23`、
  `buildToolsVersion 37.0.0`、`options.release = 21`（Java 21）、NDK `28.2.13676358`、CMake `3.22.1`。
- `versionName/versionCode` 在根 `ext` 里（`'1.0'` / `1`），实际发布版本号写在 commit message（当前最新 `0.8.11`）。
- `minSdk 23` 且**全项目未开 core library desugaring**（`app/build.gradle` 无
  `coreLibraryDesugaringEnabled`）→ **不能用 `java.util.function.*`、Stream、`List.of` 等**；
  需要函数式参数时在类内自定义 `interface`。
- 根目录 `binst.sh` / `brun.sh` / `crun.sh` 是开发者本地脚本（安装/启动/清理），默认不要动。
- `DEVELOPER.md`（`0.8.3-W` 起由旧名 `DEVELPOER.md` 改名）= 必须遵守的两条：
  **① `PathRedirect.java` 是 `io/redirect.cpp` 的 Java 实现，逻辑改动必须两边同步；
  ② lsplant 只给插件用，主项目内禁止使用。**

### 2.1 插件的构建约定（`gradle/plugin-common.gradle`）

插件 `build.gradle` 现在只有三行有效内容，其余全部由公共脚本提供：

```groovy
plugins { id 'com.android.application' }
ext.pluginId = 'kirito'                       // 决定 zip 名，也决定 applicationId
android { namespace = 'com.kirito.plugin' }
apply from: rootProject.file('gradle/plugin-common.gradle')
```

- 公共脚本按 `project.file('src/main/cpp/CMakeLists.txt').isFile()` 自动判断有没有 native：
  没有（如 `plugin-boxdebug`）就跳过 `externalNativeBuild`、abiFilters 与 Dobby 开关，
  `includeNativeLibraries=false` 只打 `classes.dex` + `boxplugin.json`。
- 产物是 **zip 不是 APK**：`./gradlew :plugin-kirito:packagePlugin` →
  `plugins/plugin-kirito/build/outputs/plugin/kirito.zip`
  （含 `boxplugin.json` + `classes.dex` + `lib/arm64-v8a/*.so`）。
- 三条不能破的约定：
  1. **依赖只能用 `compileOnly`** 引 `:Bcore:box-client` / `:Bcore:box-native`。用 `implementation`
     会把 `BlackBoxPlugin` 接口再打一份进插件 dex，宿主 `instanceof` 判定直接失败。
  2. **不能开混淆**（公共脚本已把 debug/release 的 `minifyEnabled` 都写死 false）：宿主按
     `boxplugin.json` 的 `mainClass` 字符串反射加载，混淆后必 `ClassNotFoundException`。
  3. **`boxplugin.json` 的 `id` 必须等于 zip 文件名**（`PluginManager` 校验，见 §3.6）。
- 改包名要同步四处：`namespace` / java 包目录 / `boxplugin.json` 的 `mainClass` /
  JNI 符号 `Java_<pkg>_Entry_<method>`。
- Kotlin：三个插件当前**全是纯 Java**，公共脚本也不加 `kotlin-stdlib` 依赖。但 AGP 9 的
  `android.builtInKotlin` 默认开启（根 `build.gradle` 的注释说明了这一点，因此 `buildscript`
  里没有 kotlin-gradle-plugin），所以往 `src/main/java` 或 `src/main/kotlin` 放 `.kt` 文件
  是会直接编的 —— 运行期 stdlib 由宿主提供（`Bcore/build.gradle:55` 的
  `implementation org.jetbrains.kotlin:kotlin-stdlib:2.2.10` 会随宿主 APK 一起进包），
  但插件模块自己**不要**再 `implementation` 一份，否则又是两份同名类。
- 插件自己的 native 库想用 Dobby：CMake 里 `get_filename_component(DOBBY_SOURCE_DIR
  "${CMAKE_CURRENT_SOURCE_DIR}/../../../../Bcore/box-native/Dobby-latest" ABSOLUTE)` —— 从
  `plugins/plugin-x/src/main/cpp` 上溯 **4 级**才是仓库根（`plugin-x`→`plugins`→根… 逐级数清楚）。

### 2.2 构建性能（`0.8.12-W` 做的优化，别再改回去）

基线来自 `build/reports/profile/profile-2026-11-06-21-30-28.html`（`:app:assembleDebug`，
总 2m23s）。真正的瓶颈只有三块，优化都对着它们做：

| 瓶颈 | 基线耗时 | 处理 |
|---|---|---|
| `buildCMakeDebug[arm64-v8a]` | 44.7s | 加 PCH（见下） |
| `DexingWithClasspathTransform`（box-client 的 `classes.jar`） | 27.4s | **动不了**，原因见下 |
| 库模块 javac 串行 | 8.2 + 11.7 + 5.9 + 4.0s | `org.gradle.parallel=true` 后重叠 |
| Configure Projects | 9.99s（`:app` 7.4s） | 配置缓存 |

已落地的开关（`gradle.properties` 末尾有逐条注释，这里只记「为什么」）：

- `-Xmx3072m -XX:MaxMetaspaceSize=768m`：10 个模块 + AGP 9 + D8 常驻，2g 时 dexing 阶段
  反复 Full GC。**这台机器只有 4 核 10G 且 swap 常年满（§7），堆再往上加会开始换页。**
- `org.gradle.parallel=true`：原来注释掉的理由是「decoupled projects」，本项目各模块
  确实只靠 `project()` 依赖，安全。
- `org.gradle.configuration-cache=true` + `.problems=warn`：`problems=warn` 是故意留的
  —— AGP 万一有配置期不兼容，降级为「本次不复用」，不会让开发者的构建失败。
- `org.gradle.caching=true`。
- **`org.gradle.configureondemand` 已删除**：与配置缓存不兼容，且会切碎 task graph。
  这是有意的，不要"顺手加回来"。
- `gradle/package-plugin.gradle` 里 `doLast` 不再访问 `project.*`（`project.file` /
  `project.layout` 都在配置期取值存进 local 变量）。任务执行期引用 `Project` 是配置
  缓存违规，会让条目每次被丢弃。
- **但 `dependsOn` 那一行的 `tasks.named('assembleRelease')` 必须留在 `tasks.register`
  的配置闭包里，不能提前到闭包外**：本脚本是在项目 evaluate 期间被 apply 的，那时 AGP
  还没注册 `assembleRelease`（要等 `afterEvaluate`），提前求值会直接
  `Task with name 'assembleRelease' not found in project ':plugin-boxdebug'` 构建失败。
  配置闭包是惰性的，执行时机才在 AGP 建完任务之后。

**仓库声明收敛到 `settings.gradle` 的 `dependencyResolutionManagement`**（`PREFER_SETTINGS`）。
原来 root `build.gradle` 的 `allprojects{}` 和 `app/build.gradle` 各写了一份完全相同的
6 个仓库，10 个模块各建一套 `RepositoryHandler`。`buildscript{}` 的仓库**不能**搬 ——
它解析的是构建脚本自身的 classpath。

**关掉的 buildFeatures**（都已静态确认无消费者，不是猜的）：

- `app`: `buildConfig = false`（全仓库 grep 无任何 `BuildConfig` 引用）。
- `Bcore`: `aidl = false`（该模块 0 个 `.aidl`）、`buildConfig = false`。
- `Bcore/box-client`: `aidl = false`（0 个 `.aidl`）。
- **`viewBinding = true` 必须留着**，且 `dataBindingGenBaseClassesDebug`（1.3s）不是
  databinding：`DataBindingGenBaseClassesTask` 带 `enableViewBinding` 字段，viewBinding
  也走它。**没有任何布局用了 `<layout>` 根标签**，但那个 task 依然消不掉。

#### native PCH（`Bcore/box-native/src/main/jni/prefix.h` / `prefix_vmcore.h`）

59 个 TU 的时间几乎全花在反复解析 libc/NDK/STL 头（ninja 日志里 `map_hider.cpp`
这种几百行的文件单次 8~9s）。`CMakeLists.txt` 里：

```cmake
target_precompile_headers(vmpreload PRIVATE .../prefix.h)
target_precompile_headers(vmcore    PRIVATE .../prefix_vmcore.h)
target_compile_definitions(vmpreload PRIVATE _GNU_SOURCE)
target_compile_definitions(vmcore    PRIVATE _GNU_SOURCE)
```

三个**看起来可以删、删了就静默失效**的点：

1. **`_GNU_SOURCE` 必须写在 `target_compile_definitions` 里**，不能只写在 `prefix.h` 里。
   有 15 个 TU 在文件第一行自己 `#define _GNU_SOURCE`（都带 `#ifndef` 守卫，命令行再定义
   一次是空操作）。如果命令行没有 `-D_GNU_SOURCE`，那些 TU 会在自己 define 之后进入
   GNU 模式，与 PCH 记录的宏状态不符 → **clang 静默丢弃 PCH**，编译照常成功、只是完全
   没加速。
2. **PCH 里不要放项目自己的头**（`log.h`、`io_state.h` 之类）。那些文件改得勤，一改
   PCH 就失效，等于整个模块全量重编，反而更慢。
3. **Dobby 子目录不要加 PCH**：vendored 代码、`-std=c++11`，与 vmpreload 的
   `-std=c++20 -fexceptions -frtti` 不兼容，且它 111 个 TU 大多是 arch 分支空文件。

#### 明确「动不了」的事（别再花时间试）

- **27.4s 的 `DexingWithClasspathTransform` 消不掉**：`minSdk 23 < 24` 时
  `DexingRegistration...needsClasspath()` 为真，box-client 的 `classes.jar` 必须走
  classpath desugaring。只有把 `minSdk` 提到 24 才能省掉它（产品决定，未做）。
  `android.enableApiModelingAndGlobalSynthetics=false` 也不行 —— 会把这条必需的
  classpath 一起打掉。
- **`generateDebugGlobalSynthetics`（8.7s）关不掉**：`isGlobalSyntheticsEnabled()` 在
  `debuggable && javaLevel >= 14`（本项目 Java 21）时已经为 true。
- **`android.enableNativeCompilerSettingsCache` 是死开关**：AGP 9.2.1 里只有
  `BooleanOption` 引用它，没有任何其它代码读。
- **`.cxx` 目录会因 CMake `arguments` 变化而换 hash 目录**（`.cxx/Debug/` 下已积累 4 个，
  136MB）。改 `Bcore/box-native/build.gradle` 的 `arguments` 列表 = 全新目录 + native
  全量重编。改这些参数前先想清楚。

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
  `mProcessMap`，可按 vuid+进程名查）；它 fork / exec 出来的子孙进程从 `StubManifest.CHILD_VPID_START`（100）
  起分配，**只进 `mPidsSelfLocked`**（同名不进 `mProcessMap`，否则会顶掉父记录），由
  `BProcessManager.createChildProcess(parentVpid, pid)` 登记、`onLinkClientGone(pid)` 回收。
- Hook 入口：`BlackBoxCore.java:181` 的 `BAppClient` 分支 → `:187` `HookManager.get().init()`
  → `HookManager.java:272` `injectAll()`（定义在 `:287`）。`HookManager.init()`（`:99`）自身也用
  `isVirtualProcess()` 再包一层，两处都是同一判据。
- `HiddenApiBypass.addHiddenApiExemptions("")` 在 `BlackBoxCore.java:148` → **隐藏 API 反射基本可用**。
- `injectAll()`（`:287`）对每个 `IInjectHook` **先 `injectHook()` 再按 `isBadEnv()` 打日志**：
  单条注入抛异常只被 catch 记录，不中断整轮。
  `checkEnv`（`:275`）只在 `isBadEnv()` 为真时补一次 `injectHook()`。
- 噪音：`VA-HookManager: checkEnv: XxxStub is bad env`、`getWho() returned null/`threw`,
  skip injectHook`（`ClassInvocationStub.java:73,79`）都是正常路径（服务在该 ROM 上不存在）。
  注意 `injectAll()` 的日志文案是 `injectAll: XxxStub is bad env`（`Log.e`），与 `checkEnv` 的
  `checkEnv: XxxStub is bad env`（`Log.d`）前缀不同，但都是「环境不佳仍注入」的正常路径。

### 3.2 Hook 框架（`box-client/.../hook/`）

| 类 | 作用 |
|---|---|
| `IInjectHook` | `injectHook()` + `default boolean isBadEnv() { return false; }`（只影响日志） |
| `HookManager` | 收集 Injector、`injectAll()`、插件事件派发 |
| `ClassInvocationStub` | **Java 层代理**基类（120 行）：`injectHook()`(:67) = `getWho()` → 判空 → `createProxyInvocation(mBase)`(:82/:51) → `PluginEvent.ON_PREPARE_PROXY` → `inject(mBase, proxy)` → `onBindMethod()`；`invoke()`(:98) 按方法名取 `MethodHook`，未命中/未启用 → `method.invoke(mBase,args)`（只 unwrap 真正的 `InvocationTargetException`，cause 为 null 时抛原异常） |
| `MethodHook` | `getMethodName()` **默认返回 null** → 必须覆写或走 `addMethodHook(String, MethodHook)`，否则 map 里是 null 键，永远命中不到；`beforeHook` 非 null 短路、`afterHook`、`isEnable()` 默认 `isVirtualProcess()` |
| `BinderInvocationStub` | **legacy binder 代理**（继承 `ClassInvocationStub` 并 `implements IBinder`）：反射 `IBinder`/`IInterface`（`java.lang.reflect.Proxy`）；`getMarshallingBinder()`(:40) = `new BinderProxy(baseBinder, proxy)`；`replaceSystemService(name)`(:111) 委托 `(name, IBinder)`(:115) 写 `ServiceManager.sCache`；⚠️ `queryLocalInterface()`(:80) 返回 reflect.Proxy（见 §3.3） |
| `BinderProxy` | 自实现 `Binder` 外壳：`queryLocalInterface`(:72) 有 local 就返回 local，`onTransact`(:84) 原样转发 base（**不跑 hook**） |
| `BinderInvocationStubX` | 较新的 binder 级代理：拦 `transact`(SmartBinderHandler) 按 code→方法名 hook；`getMarshallingBinder()`(:422) 用 `new BinderProxy(proxyBinder, null)` 规避 reflect.Proxy 泄露 |
| `BinderMethodHook` | binder 级 hook：`beforeHook(Object[] args)` / `afterHook(Object result[, Method])` |
| `InvocationBridgeBinder` | **给系统 AIDL 接口用的真实 `Stub$Proxy` 桥接 Binder**（见 §3.3 修复模板） |
| `base/` | `ResultStaticMethodHook`、`ReplaceCallingPkgMethodHook`、`ReplaceSpecPkgMethodHook` 等一批 `MethodHook` 子类（各 stub 的常用套路） |
| `delegate/` | `InstrumentationDelegate`、`AppInstrumentation`、`ContentProviderDelegate`、`ServiceConnectionStubX`、`ActivityLifecycleDelegate` |
| `fixer/` | `ContextFixer`（attribution source、包名、Base 重定向）、`ActivityFixer` |
| `proxies/` | 50 个目录，每个系统服务一个（`am`、`pm`、`context`、`app`、`telephony`…） |

系统服务入口两种写法：
- `ActivityManagerStub`（`proxies/am/`）：`getWho()` = `Singleton.get.call(ActivityManagerOreo.IActivityManagerSingleton.get())`，
  `inject()` = `Singleton.mInstance.set(...)`；**覆写 `createProxyInvocation`(:94)** 返回真实 `IActivityManager$Stub`。
- `ActivityTaskManagerStub`：`getWho()` = `IActivityTaskManager.Stub.asInterface(ServiceManager.getService("activity_task"))`，
  `inject()` = 把 `proxyInvocation.asBinder()` 放进 `ServiceManager.sCache`；**已迁移到
  `ClassInvocationStub` + `InvocationBridgeBinder`**（与 `ActivityManagerStub` 同一套路，见 §3.3）。
- mirror 用法：`RefObject`、`Singleton.get.call(obj)`、`RefStaticMethod`；包在 `Bcore/android-mirror/.../mirror/android/...`。

### 3.3 硬规则：`java.lang.reflect.Proxy` + ART CheckJNI（最重要的一条）

**现象**

```
JNI DETECTED ERROR IN APPLICATION: the return type of CallIntMethodV does not match
int android.app.IActivityManager.getLaunchedFromUid(android.os.IBinder)
    in call to CallIntMethodV
    from int com.ola.star.codez.jni.X.r(java.lang.String, int)
```

之后必跟 `Runtime aborting...` → SIGABRT / SIGSEGV（第二段栈常在 `libvmpreload.so`
`box::io::hooked_execve`）。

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

**修复模板（已落地，`0.7.84`）**

- `InvocationBridgeBinder extends Binder`（`hook/InvocationBridgeBinder.java:44`）：
  构造 `(IBinder target, ClassInvocationStub stub, Object base)`（`:55`）；反射扫
  `TRANSACTION_*` 常量建 code→方法名表；`onTransact`(:114) 命中已注册且 `isEnable()` 的 Hook 时
  本地 `enforceInterface` + decode 参数 + `stub.invoke(null, method, args)` +
  `reply.writeNoException()` + 按声明返回类型回写；否则 `data.setDataPosition(0)` 走
  `forward(...)`(:148) 原样 `target.transact`。解码长度不符/异常一律退化为转发（只丢 hook 不崩）。
- `ActivityManagerStub.createProxyInvocation`(:94) → `Class.forName("android.app.IActivityManager$Stub")
  .getMethod("asInterface", IBinder.class).invoke(null, bridge)`，失败回退 `super`。
- `ClassInvocationStub` 为此新增 `createProxyInvocation(Object)`(:51) 工厂与
  `getMethodHookFor(String)`(:58)。

### 3.4 Binder 编解码约定（写桥接 / binder hook 时必读）

- AIDL `writeTypedObject` = presence `int`(0/1) + `writeToParcel`；`writeTypedList` 同理逐项。
  `Parcel.writeBundle` 是**长度前缀**（null → `writeInt(-1)`），与 typed-object 不同。
- `writeInterfaceToken` / `enforceInterface` 是 **native**；`Parcel::writeInterfaceToken` 在非 RPC 事务里
  先写 **3 个 int32**（StrictModePolicy、calling WorkSource uid、`kHeader=B_PACK_CHARS('S','Y','S','T')`），
  之后才是 `writeString16(描述符)`。只 `readString()` 会错 12 字节 —— 这是
  `BinderInvocationStubX.parseParamsFromParcel` 的历史 bug，**已修**（见 §5.1）。
- 拦在**调用方** `transact()` 上时 `data` 的数据指针停在**末尾**（参数已全部写完），
  必须 `setDataPosition(0)` 回到开头才能解析，读完还原成进入时的位置再转发。
- 返回值回写按**方法声明类型**，不是运行时类型：`void` 不写；boolean/int/long/float/double 直写；
  String→`writeString`；IBinder→`writeStrongBinder`；IInterface→`writeStrongBinder(asBinder())`；
  `List<String>`→`writeStringList`，其它 List→`writeTypedList`；Parcelable（`Intent`/`ComponentName`/
  `ContentProviderHolder`/`ParceledListSlice`）→presence+`writeToParcel`；其余 `writeValue`。
- 参数解码按**声明参数类型**；接口类型走 `$Stub.asInterface(readStrongBinder())`。
- Parcelable 反射解码一律走公开的 `Parcelable.Creator` 接口（匿名 Creator 实现类不可访问）。

### 3.5 服务 hook 现状 / 死代码

- `IActivityManager`（Android 16 AIDL 见 `.tmp/aosp/IActivityManager16.aidl`）里真实存在：
  `getContentProvider`、`startService`/`stopService`/`bindService`/`bindServiceInstance`/`unbindService`、
  `broadcastIntent(-WithFeature)`、`registerReceiver(-WithFeature)`/`unregisterReceiver`、
  `getIntentSender(-WithFeature)`/`sendIntentSender`、`peekService`/`publishService`、
  `getRunningAppProcesses`/`getServices`/`getCurrentUser`/`isUserRunning`、`grantUriPermission`、
  `finishActivity`、`getHistoricalProcessExitReasons`、`getLaunchedFromUid`（**本项目不需要 hook**：
  访客与宿主同 uid，系统返回的就是 `Process.myUid()`）。
- 从 12 → 16 大量方法从 `IActivityManager` **迁到 `IActivityTaskManager`**：
  `startActivities`/`getCallingPackage`/`getCallingActivity`/`activityResumed`/`activityDestroyed`/
  `setTaskDescription`/`shouldUpRecreateTask`/`startNextMatchingActivity`/`getPackageForToken` 等，
  因此 `ActivityManagerStub` 里挂这些 `CommonStub` Hook 实际是**死代码**（ATMS 才是生效的那份）。
- `getContentProvider` 的返回值会被 `ContentProviderHolder` 序列化：Java wrapper Proxy 在 Parcel 里
  只剩底层 binder，所以新增 `proxies/context/providers/ProviderCallBridge.java`，只接管
  `IContentProvider.call` 事务，把 settings 的 `call` 回到 `SettingsProviderStub` 的虚拟读写；
  `SettingsProviderStub.invoke` 的 `asBinder` 分支已改为 `ProviderCallBridge.wrap(mBase.asBinder(), this)`。
  - **Android 16 的 framework 已没有 `android.content.IContentProvider$Stub`**（`Class.forName` 抛
    `ClassNotFoundException`）。事务号改读接口自己的 `IContentProvider.CALL_TRANSACTION`（= 21，
    即 `FIRST_CALL_TRANSACTION + 20`），取不到时用该值兜底。
  - `call` 真正走 binder 的签名首参是 `AttributionSource`（5 参）；首参为 String 的 4 参重载不是事务编码。
  - Android 16 的 `ContentProviderProxy.call` 对 AttributionSource 直接 `writeToParcel`、对 Bundle
    直接 `writeBundle`（**均无 presence 位**），返回值也按 `writeBundle`。旧版本可能用
    `writeTypedObject`（带 presence 位），所以桥接把「Parcelable 带不带 presence」和「Bundle 带不带」
    当两个独立 bit，四种组合各试一次，只有 `dataPosition()==dataSize()` 才接管。
  - **坑**：同进程桥接是本地 Binder，`Binder.transact()` 直接回调 `onTransact()` 不置
    `sIsHandlingBinderTransaction`，所以 `AttributionSource$1.createFromParcel` 必抛
    `SecurityException: AttributionSource should be unparceled during a binder transaction...`。
    正确解法：读 `AttributionSourceState`（public AIDL 类，其 CREATOR 无此校验）再走
    `public AttributionSource(AttributionSourceState)` 构造；uid/包名随后由 `replaceAttributionSource` 改写。
- `ContentProviderDelegate` 现在只有静态方法（`update`/`init`/`clearSettingProvider`），
  本身不再是 `ClassInvocationStub`；历史上那段 `injectHook()` 实现已确认废弃并删除（见 §5.5-5）。
- **编译坑**：`UserHandle.getUserId(int)` 是 `@hide`，android.jar 里没有（`找不到符号`）。
  取 user id 一律走 `BUserHandle.getUserId(Process.myUid())`（`box-share/.../server/user/BUserHandle.java`）。
- **广播 userId 越权**：访客 `sendBroadcastAsUser(..., user 1)` 时，真正执行 Binder 调用的是宿主
  （uid `u0a205`, user 0），框架报 `Permission Denial: ... asks to run as user 1 but is calling
  from uid u0a205; this requires INTERACT_ACROSS_USERS_FULL`，且每毫秒刷一条。
  修法：`MethodParameterUtils.replaceBroadcastUserId(Object[] args)`(:85) 取 `args.length - 1`
  （两种广播的 `int userId` 都在最后），是 `Integer` 就收敛到 `BUserHandle.getUserId(Process.myUid())`，
  在 `BroadcastIntent.hook` 里 `method.invoke` 之前调用。
  ⚠️ 不要和 `replaceLastUserId`(:64) 混用：后者只在「值 == `BClient.getUid()`」时替换。
- `MethodParameterUtils` 里已有可复用工具：`replaceFirstAppPkg`(:32)、`replaceLastUserId`(:64)、
  `replaceBroadcastUserId`(:85)、`replaceGuestCallingPackage(Object[])`(:159) 与
  `replaceGuestCallingPackage(Method, Object[])`(:169)（后者只处理签名里声明为 `String` 的位置）。
- **`INotificationManager` 有两套完全不同的语义，混起来就会崩**（`hook/proxies/notification/NotificationManagerStub.java`）：
  - 渠道/分组**读写**全部走 BlackBox 自己的服务端存储（`BNotificationManagerService`），**绝不落到真实
    NotificationManagerService**；只有 toast/zen/policy 一类留在真实服务上，用
    `ReplaceCallingPkgMethodHook` 把包名换成宿主。
  - **服务端存储的桶 key 是「访客包名」**（`packageName + "#" + userId`，写入时取调用进程的
    `ProcessRecord.getPackageName()`），而 AIDL 里的 `callingPkg` 参数常常是
    `Context#getOpPackageName()`——它已被 `ContextFixer` 改写成**宿主包名**。所以
    `getNotificationChannels(callingPkg, targetPkg, userId)` 不能直接把 `args[0]` 当桶 key，
    必须先挑「已安装的访客包名」：`NotificationManagerStub.resolveGuestPackage(Object[])`。
  - `getNotificationChannelGroupsWithoutChannels(String pkg)` 是 Android 16 新增的
    **IpcDataCache 专用**接口（`NotificationManager$2.apply` →
    `NotificationManager.getNotificationChannelGroups()` 走 `mNotificationChannelGroupsCache`）。
    它以前没 hook，带着访客包名落到真实服务 → `checkCallerIsSameApp` 抛
    `SecurityException: Package <guest> is not owned by uid <host>`，崩在 `QQ_COMMON` 线程
    （`NotificationHandler.<init>`），访客进程直接被杀。**只要客户端升级到走缓存分支，
    任何没 hook 的 `...WithoutChannels` 都是必崩点**，加新 hook 时先确认 AIDL 里有几个变体。
  - 该接口约定「只回分组头、不带渠道」（客户端随后按 groupId 从渠道缓存挂回来），而服务端
    `handleNotificationGroup` 存的是带 `mChannels` 的分组；返回前要用
    `mirror.android.app.NotificationChannelGroup.mChannels` 把渠道清空
    （`setChannels` 是 @hide，编译期不可见），否则渠道会挂两遍。
  - `createNotificationChannels`/`createNotificationChannelGroups` 的第二个参数在 Android 11+
    是 **`ParceledListSlice` 而不是 `List`**，`arg instanceof List` 永远为 false，
    必须用 `ParceledListSliceCompat.getList(arg)` 解包（`ParceledListSliceCompat` 原来没有
    `getList(Object)`，本次新加）。不解包的话渠道/分组创建被**静默丢弃**，没有任何报错。
  - `getConversationNotificationChannel(callingPkg, userId, pkg, channelId, returnParent, conversationId)`
    的渠道 id 是 **args[3]**，不是最后一个 String（最后一个是 conversationId）；服务端用
    `canNotifyAsPackage` 判定，访客调用必抛 `Pkg <guest> cannot read channels for ...`，
    已在客户端直接降级成普通渠道查询。
  - 其余同样会抛「not owned by uid」的入口（都是 `checkCallerIsSameApp(pkg)`）：
    `isPackagePaused` / `areBubblesAllowed` / `shouldHideSilentStatusIcons` /
    `setNotificationDelegate` / `getNotificationDelegate` / `canNotifyAsPackage` /
    `getPackageImportance` / `canBePromoted` / `getAppActiveNotifications`，
    全部用 `ReplaceCallingPkgMethodHook`；`getBubblePreferenceForPackage(String pkg,int uid)` 用
    `ReplaceUidAndPackageMethodHook(name, 0)` 成对改写包名+uid。
  - **守卫分三类，处理方式不同**（逐个到 `NMS16.java` 核过）：
    1. `checkCallerIsSameApp/checkCallerIsSystemOrSameApp(pkg)` → 换宿主包名就能过（上面那些）。
    2. `checkCallerIsSystem()` / `enforceSystemOrSystemUI()` / `checkCallerIsSystemOrSystemUiOrShell()`
       → **只认 system，换包名无用**，只能拦下来给类型正确的默认值：`FixedResultHook(name, result)`。
       典型：`getActiveNotifications*`（还叠加 `ACCESS_NOTIFICATIONS` 签名权限 + appops）、
       `getHistoricalNotifications*`、`canShowBadge/setShowBadge/isImportanceLocked`、`clearData`、
       `setHideSilentStatusIcons`、`silenceNotificationSound`、`deleteNotificationHistoryItem`、
       `getEnabledNotificationListeners*`、`getAllowedAssistantAdjustments`、`get*NotificationAssistant`、
       `getNumNotificationChannelsForPackage`/`getDeletedChannelCount`/`getBlockedChannelCount`/
       `onlyHasDefaultChannel`（用 `CountChannelsHook` 实测服务端存储数量）、
       `getRuleInstanceCount`、`matchesCallFilter`、`isInCall`、`getZenModeConfig`、`getDefaultZenPolicy`。
       同类还有一整批启动期探测接口（QQ/TIM 会成片调用，**任何一次未捕获的 SecurityException 都会
       杀掉访客进程**），本次一并拦成默认值：`hasSentValidMsg` / `isInInvalidMsgState` /
       `hasUserDemotedInvalidMsgApp` / `setInvalidMsgAppDemoted` / `hasSentValidBubble` /
       `allowAssistantAdjustment` / `disallowAssistantAdjustment` / `setBubblesAllowed` /
       `areBubblesEnabled` / `isPermissionFixed` / `setNotificationPolicyAccessGrantedForUser` /
       `getAllowedNotificationAssistantForUser` / `setNASMigrationDoneAndResetDefault` /
       `isSystemConditionProviderEnabled` / `cleanUpCallersAfter` / `getEffectsSuppressor` /
       `unlockNotificationChannel` / `unlockAllNotificationChannels` / `getPackagesBypassingDnd` /
       `getNotificationHistory`。**返回值类型必须对得上**：`removeAutomaticZenRules` 返回 boolean，
       给 null 会在访客侧自动拆箱 NPE；`getAutomaticZenRuleState` 返回 int；集合类返回
       `emptyParceledListSlice()` 而不是 null（客户端普遍直接 `.getList()`）。
    3. `enforcePolicyAccess(pkg|uid, method)`（NMS16.java:6449/6458）→ **先看 `MANAGE_NOTIFICATIONS`
       权限，再查调用者是否为授权的 condition provider**，换包名完全救不了。勿扰/自动规则整族
       （`get/setAutomaticZenRule*`、`getAutomaticZenRules`、`setInterruptionFilter`、
       `setNotificationPolicy`、`setNotificationPolicyAccessGranted`、`setZenMode`、
       `setManualZenRuleDeviceEffects`）统一 `FixedResultHook` 成空状态，**不要**再注册
       `ReplaceCallingPkgMethodHook` 同名项——`ClassInvocationStub.addMethodHook` 是
       `Map.put`，后注册的会静默覆盖先注册的（本次踩过：`setNotificationPolicy` 等 4 个名字重复注册）。
  - 监听器/条件提供者那一族参数是 `ComponentName` 而不是包名：
    `checkCallerIsSystemOrSameApp(component.getPackageName())` → `ReplaceComponentPkgHook`
    把组件包名换成宿主（`isNotificationListenerAccessGranted` / `isNotificationAssistantAccessGranted`）；
    但 `setNotificationListenerAccessGranted*` 换完包名还要过 `checkNotificationListenerAccess()`
    （`MANAGE_NOTIFICATION_LISTENERS` 签名权限）或 `INTERACT_ACROSS_USERS`，
    `requestBind*` 换完包名会去改**宿主**的监听器状态——这几类直接 `FixedResultHook` 成 null 空操作。

### 3.6 插件系统（`box-client/.../plugins/` + `plugins/` 源码目录）

四个类就构成全部 ABI：`BlackBoxPlugin`（`boolean onLoad(File pluginDir)` +
`default void onEvent(PluginEvent, Object...)`）、`PluginDescriptor`、`PluginEvent`、`PluginManager`。

- **`API_VERSION = 1` 是硬校验**（`PluginManager.java:37`、`:272`）：`boxplugin.json` 的
  `apiVersion != 1` 直接拒绝加载。api1 只提供事件回调，**没有**任何「读内存 / 下 hook」的宿主 API
  —— 插件要 hook 就自己用 lsplant / Dobby（`compileOnly` 引 `:Bcore:box-native`）。
- **七个**必填字段（`readDescriptor`，`:260`）：`apiVersion`、`id`、`name`、`description`、
  `versionCode`、`dex`、`mainClass`；少一个或类型不对就抛 `IOException`，插件被静默忽略
  （日志 `Ignoring invalid plugin archive`）。
- **`id` 必须等于 zip 文件名**（`:281` `if (!expectedId.equals(id) ...)`），`isValidId` =
  `[A-Za-z][A-Za-z0-9_.-]*`。这条是插件最常见的手工错误：改 `boxplugin.json` 的 id 忘了改产物名。
- 目录：安装包放 `context.getFilesDir()/plugins/<id>.zip`（`:47`）；运行期从
  `BEnvironmentX.PrivateRoot.Cache.getDir()/plugins/*.zip` 读、解压到 `<cache>/<id>`（`:150`），
  `syncInstalledPlugins`（`:113`）负责 files→cache 的同步与孤儿清理。**`importPlugin` 先写
  `<id>.zip.importing` 再改名**，避免半个 zip 被当成合法插件。
- 加载：`DexClassLoader(dex, <pluginDir>/odex, nativePath, BlackBoxPlugin.class.getClassLoader())`
  → `loadClass(mainClass)` → `isAssignableFrom` 校验 → `onLoad(pluginDir)`；返回 `false` 即放弃
  （`Plugin declined loading`），**没有重试**。dex 与 `lib/**.so` 在加载前被 chmod 成只读（`:179`/`:233`）。
- **启用 / 禁用 = 改文件名**（`PluginManager.DISABLED_SUFFIX = ".disable"`，
  `setPluginEnabled(context, id, enabled)`）：禁用即 `<id>.zip` → `<id>.zip.disable`，启用反向改名。
  **没有状态文件**，启用状态一律由文件名推导（`resolveId` / `isEnabledArchive`）。
  - `getInstalledPlugins` 两种后缀都扫，`PluginDescriptor.enabled` 由文件名决定，所以 UI 能列出被禁用的插件；
  - `loadPlugins` 只扫 `.zip`，禁用插件天然不加载；
  - `syncInstalledPlugins` 不把 `.zip.disable` 同步进 cache，且清理循环会删掉它残留的 cache 副本与
    `<cache>/<id>` 解压目录 —— 这是「禁用后重启虚拟应用即不生效」的实现点；
  - 禁用前已经在运行的进程不会卸载（见下条 no unload）。
- 宿主侧 UI：`PluginManagerActivity` 用 `RecyclerView` + `PluginAdapter`（`item_plugin.xml`，右侧
  `SwitchCompat`），滑动开关调 `setPluginEnabled`；切换失败会 `refreshPlugins()` 把开关拨回真实状态。
- 事件（`PluginEvent`）：
  | 事件 | args |
  |---|---|
  | `ON_CLIENT_INIT` | `[0]` `ClientConfig` |
  | `ON_CLIENT_BIND_APPLICATION` | `[0]` packageName、`[1]` processName |
  | `AFTER_APPLICATION_CREATE` | `[0]`、`[1]`、`[2]` guest `Application` |
  | `ON_PREPARE_PROXY` | `[0]` 代理 Class、`[1]` 真实 Class（`ClassInvocationStub.java:84`；binder 级的 `BinderInvocationStubX.java:69,70` 会连发两次） |
  派发点在 `BClient.java`：`ON_CLIENT_INIT` `:172`、`ON_CLIENT_BIND_APPLICATION` `:269`、
  `AFTER_APPLICATION_CREATE` `:524`（第三个参数就是 guest `Application`，插件要 `Class.forName`
  访客类必须用它的 `getClassLoader()` —— 插件自己的父加载器是宿主的，看不到访客 APK）。
  `onEvent` **不在主线程**（随 hook 点走），插件自己做线程切换；单个插件抛异常只被 catch 记日志。
- **插件没有 unload**：`LOADED_PLUGINS` 只增不减，`removePlugin` 只删磁盘文件，已加载的类
  留在进程里直到退出。所以插件的静态状态要自己保证幂等。
- 加载时机：`client/ClientMain.java:34` 的 `PluginManager.loadPlugins(BEnvironmentX.PrivateRoot.Cache.getDir())`
  —— 在 `VMCore.load()` / `VMCore.fakeBuild()` / `Loader.hookLog()` 之后。所以在 `onLoad` 里
  native 侧已经可用（`VMCore` 已 load），但**还没到 `AFTER_APPLICATION_CREATE`**，此时拿不到
  guest Application，要等事件。
- 宿主侧 UI 入口：`app/src/main/java/xin/micro/blackboxa/view/plugins/PluginManagerActivity.java`。
- DexKit 在插件里用：`System.loadLibrary("dexkit")` 必须显式调（`DexKitCompat` 已封装），
  bridge 很贵，按需开、用完关、结果缓存。

### 3.7 Xposed 支持（`Bcore/box-xposed/`）

独立 Gradle 模块，被 `box-client` 以 `implementation` 依赖，唯一调用点是
`BClient.handleBindApplication`（在 `LoadedApk.makeApplication` **之前**）。完整文档见
`Bcore/box-xposed/README.md`，这里只记读代码看不出来的部分。

- **路径**：`<virtual>/cache/xposed/`（`XposedPaths.root()`）。`config.json`、模块归档
  `xxx.apk` 都在这一层；解压产物在 `lib/<id>/`（native）与 `odex/<id>/`（DexClassLoader）。
  整个宿主**共享一份**配置与归档，不按访客拷贝。
- **config.json schema**：`{apiVersion:1, enabled:bool, modules:[{id, apk, enabled, scope}]}`。
  `id` 正则 `[A-Za-z][A-Za-z0-9_.-]*`、`apk` 必须匹配 `[A-Za-z0-9][A-Za-z0-9_.-]*\.apk`（防路径穿越），
  `apk` 缺省 = `<id>.apk`。**解析单条容错**：坏条目跳过并打日志，只有 JSON 语法错或
  `apiVersion != 1` 才整体停用；文件不存在 = `XposedConfig.empty()`，**永不抛异常**。
- **scope 语义（用户拍板）**：两维「访客包名 + 访客进程名」。`"all"` / `{"all":true}` /
  省略 三种写法等价于无约束；`packages`/`processes` 各自支持精确、`com.x.*` 前缀、`*`；
  `processes` 还允许只写冒号后的段（`:remote` 或 `remote` 都能命中 `pkg:remote`）。
  两个列表都空时**视为 all**（不是「谁都不匹配」），这点容易写反。
- **模块 APK 的入口声明只有 `assets/xposed_init`**（一行一个类名，`#` 注释），
  与 Xposed 规范一致；不看 AndroidManifest 的 meta-data。
- **DEVELOPER.md 的 lsplant 禁令有唯一例外**：`hook/XposedHookEngine.java` 是全项目唯一
  import `xin.micro.blackbox.lsplant.*` 的地方（`de.robv.android.xposed.XposedBridge` 只转调它）。
  以后换 hook 后端只改这一个文件。**不要在别处再 import lsplant。**
- **一个目标方法只能有一条 LSPlant hook**：引擎维护 `Member → 回调链`，第一次 hook 时装
  LSPlant，后续只往链上加，链空了才 unhook。回调按 `priority` **降序**执行
  （`PRIORITY_HIGHEST=10000` 最先），同 priority 按注册顺序（用不可变快照，调用期间不持锁，
  否则回调里再 hook 会死锁）。
- **类加载器必须是 parent-first**：`DexClassLoader(..., XposedBridge.class.getClassLoader())`，
  保证模块自带的 `de.robv.android.xposed.*` 不起作用、不会出现两份 `XposedBridge` 各记一套 hook 状态。
- **依赖方向不能反**：`box-client → box-xposed → {box-share, box-native}`。box-xposed 拿不到
  `BClient`（会成环），所以包名/进程名由调用方传参；`XSharedPreferences` 找模块配置时直接扫
  `<virtual>/data/user/*/<pkg>/shared_prefs/`，不走 `BEnvironmentX.PrivateRoot.Data.App`。
- **与真实 Xposed 的差异**：没有 zygote —— `handleLoadPackage` 是**每进程一次**（一个应用 N 个
  进程 = N 次）、`initZygote` 也是每进程一次且 `startsSystemServer` 恒 false；**资源替换未实现**
  （`IXposedHookInitPackageResources` 只做编译兼容，加载时打警告）；模块回调抛异常被**吞掉**并记日志
  （before 阶段出错按返回值默认值短路），确保模块写错不带崩访客。
- **必须对齐 Xposed api82 的二进制签名**（这是「模块装了但不生效」的头号原因）。模块按官方
  api82 jar 编译，调用点在链接期绑定签名，**返回类型对不上就是 `NoSuchMethodError`**。已核对：
  `XposedBridge.XPOSED_BRIDGE_VERSION` 是 `public static final int = 82`；
  `getXposedVersion()` 返回 **int**（早期错误地返回过 String）；`hookAllMethods` /
  `hookAllConstructors` 返回 **`Set<Unhook>`**（早期错误地返回过 int）；
  `hookMethod(Member, XC_MethodHook)`；`invokeOriginalMethod(Member,Object,Object[])`（语义不完整、
  已 @Deprecated）；`deoptimizeMethod/Constructor` 存在但是空实现。**`XC_MethodHook extends
  XCallback`**、`IXUnhook<T>` 是**带类型参数的接口**（有 `getCallback()`）、
  `XC_LoadPackage.LoadPackageParam extends XCallback.Param` —— 模块会 `param.getExtra()`，
  这些类型/继承关系缺一个就在链接期炸。框架自己的标识走非 api82 的 `getFrameworkName()`。
- **`XposedHelpers.findAndHookMethod` 家族必须存在**（`findAndHookMethod(Class|String,
  ...)` / `findAndHookConstructor(...)`）：几乎每个模块第一行就是它，早期没实现时模块全部
  「加载成功但什么都不做」。约定是「参数类型在前、回调在最后」，最后一项必须是 `XC_MethodHook`。
- **`findMethodBestMatch` 遇到重载绝不能抛 "ambiguous"**（真机踩到）。模块调
  `XposedHelpers.callMethod(obj, "setAccessible", true)` 这类「只给值、不给签名」的入口时，
  必须按**实参可赋值性**挑重载：`AccessibleObject.setAccessible` 在 android.jar 里有
  **两个**重载（`(boolean)` 和静态 `(AccessibleObject[], boolean)`），旧的「按名字判重载 →
  ambiguous」直接把模块所有 hook 挡掉（一次启动刷上百行 `NoSuchMethodError`）。
  正确做法：先按 Class 精确匹配，失败再沿继承链找「参数个数相同且每个实参能赋给形参」的第一个
  （含基本类型装箱匹配，`Boolean.class != boolean.class` 这点最容易写错）。
- **不要在类加载器里逐类打日志**：模块一启动会加载上万个类（okhttp / fastjson2 / compose），
  一行一个类会把 logcat 彻底淹没、真错误反而找不到。改成只累计计数，模块装载完打一行
  「模块 dex 命中 N 个类，回退宿主 M 个」。
- **`assets/xposed_init` 的解析要健壮**：去 UTF-8 BOM（Windows 记事本会写，不去掉第一个类名
  就带 `\uFEFF` → ClassNotFoundException）、支持行尾 `#` 注释、粗校验类名形如 `a.b.C`（挡掉
  路径 / 空格 / `.java` 后缀这类手写错误）。缺 `classes.dex` 时不判无效但要在界面上标出来。
- **日志 tag 统一 `BlackBoxXposed`**（`XposedLog`），按阶段打了固定前缀
  `[config]`/`[scope]`/`[inspect]`/`[loader]`/`[hook]`/`[call]`，排查顺序就是日志顺序：
  配置没读到 → 作用域没命中 → APK 缺失 → 入口实例化失败 → handleLoadPackage 抛异常 →
  **新增 hook 目标 0 个**（最后这条最能区分「模块跑了但没挂上 hook」）。
  `XposedLog.describe(Throwable)` 打异常链（最内层原因才是真因），`XposedHookEngine.hookedMethodCount()`
  看当前进程挂了多少目标。
- **管理界面要显示模块 API 版本**：读 APK manifest 的 `xposedminversion`（`XposedApkMetadata`，
  走 `PackageManager.getPackageArchiveInfo`，不加载代码），高于 82 时标注「可能加载失败」；
  同时显示「N 个入口 / native / classes.dex」诊断行，点击模块弹详情并可一键复制。
- **模块 APK 必须先去掉写位才能喂给 DexClassLoader**（真机实测踩到）。ART 的
  `DexFile.openDexFileNative` 一进来就 `access(W_OK)`，可写就抛
  `SecurityException: Writable dex file '…' is not allowed.`；从外部推/导入的 APK 权限
  通常是 `0664`。两处处理：导入时 `chmod 0444`（`importModule`），运行期兜底
  `XposedModuleLoader.ensureReadableDex`（chmod 不生效就复制到 `cache/xposed/dex/<id>/` 再加载）。
  **`dex/<id>/` 不能并到 `odex/<id>/`**：后者是 DexClassLoader 的 dex 输出目录，塞 `.apk`
  会被 ART 当待优化产物扫到。
- **解压 native 库的 EACCES 坑**：旧实现把 `.so` chmod 成 `0444` 后，下次
  `new FileOutputStream(target)` 直接 EACCES，而且第一处异常会 `throw` 掉整个循环
  （一个无关的 `libandroidx.graphics.path.so` 失败就导致所有 native 库都没解出来）。
  现在：已有且大小一致就跳过 → 否则先 `delete()` 再写 → 单个文件失败只记日志继续。
- **别用 `Bundle.getString()` 读 meta-data**：类型不符时它会调 `typeWarning` 打一条带完整
  调用栈的 `W Bundle`，栈里全是本框架的类名，看起来像错误。改用 `Bundle.get()` 取原值。
- **模块的类加载器必须「框架类父优先 + 模块类子优先」**（`XposedModuleClassLoader`），
  不能用裸 `DexClassLoader`。表现（真机实测）：`NoSuchMethodError: No static method
  e(Ljava/lang/Object;Ljava/lang/String;)V in class Lkotlin/jvm/internal/Intrinsics
  (declaration of 'kotlin.jvm.internal.Intrinsics' appears in .../base.apk)` —— 括号里
  指向 **base.apk** 就是宿主的那份。模块自带 R8 过的 kotlin stdlib（`checkNotNull` 被改名成
  `e`），parent-first 下先撞上宿主里**混淆结果不同**的同名类，模块调用点就找不到方法。
  判定顺序：`de.robv.android.xposed.` / `xin.micro.blackbox.` / `java.` / `javax.` /
  `android.` / `dalvik.` / `com.android.` 等前缀走父优先，其余先 `findClass` 再退回父。
  并发用**按类名分片**的静态锁表（`LOAD_LOCKS`，16 把），**不能**用
  `getClassLoadingLock(name)` —— 那是 libcore 的 bootclasspath-only 方法，**android.jar 里
  根本没有**，AGP 编译直接 `找不到符号`；也不能 `synchronized(this)`（加载 A 时可能触发
  加载 B，全局锁互等）。
- **`gradle/consumer-rules.pro` 必须 keep kotlin stdlib 的公开 API**（`kotlin.jvm.internal.**`、
  `kotlin.text.**`、`kotlin.collections.**`、`kotlinx.coroutines.**` 等）。原因：子优先只救
  「模块打包了 kotlin」的情况；「模块没打包、直接用宿主那份」时，宿主 release 包 R8 会把
  `kotlin.jvm.internal.Intrinsics` 改名成 `e` 之类，任何按官方签名调用的 Kotlin 模块必崩。
  **debug 包不跑 R8 所以不复现，只有 release 包才炸** —— 最容易漏的一条。
- **模块「加载完成」不等于「生效」**：入口全部抛异常时 `[hook] 新增 0 个` 以前也是 I 级日志，
  看起来像成功。现在 0 个走 `stageError` 明确报「已装载但未生效」，并提示去看异常。
- ⚠️ **`javac -cp android.jar` 验证不到「JDK 有、android.jar 没有」的方法**。JDK 21 的
  `--release` / `-source 21` 会让 `java.*` 从 **JDK 的 platform module** 解析，android.jar
  只当普通 classpath；而 AGP 把 android.jar 当 bootclasspath。结果是
  `getClassLoadingLock` 这类 libcore 私有方法在本地编译通过、AGP 下 `找不到符号`。
  `-bootclasspath` / `-Xbootclasspath/p` 又与 `--release 21` 互斥（只允许 `-source 8`，
  但 `-source 8` 不支持 lambda）。**校验办法**：把 android.jar 里的
  `java/**/*.class` 解出来，`javap -p <解出的文件>`（**不能** `javap -cp android.jar java.lang.X`，
  它同样优先走 JDK），再和我们源码里对该类成员的调用比对。写涉及
  `ClassLoader` / `PackageManager` / `Bundle` 等系统类的子类或反射代码时必须过这一步。
- **管理界面（`app` 侧）**：入口在 `MainActivity` 溢出菜单 `main_xposed`（`menu_main.xml`，
  用户选的是「加到现有溢出菜单」而不是新建 DrawerLayout），页面是
  `app/.../view/xposed/XposedManagerActivity`（纯代码 LinearLayout，布局风格与
  `PluginManagerActivity`/`LinkProcessActivity` 一致，列表行才用
  `res/layout/item_xposed_module.xml`）。手势：**点击改作用域、长按删除**、右侧开关启停。
- **管理逻辑全在 `manage/XposedModuleManager`**，`app` 不碰文件与 JSON。三条容易写错的约定：
  1. **启停只改 `modules[].enabled`，不改 APK 文件名**（用户拍板）。这点与插件系统
     `<id>.zip` ↔ `<id>.zip.disable` **相反**，照抄插件实现会写出运行期不认的孤儿文件。
  2. **编辑走 `XposedConfigJson`（JSONObject 原地改 + 固定键序输出 + tmp→rename 原子替换），
     不走 `XposedConfigParser`**：解析器会丢掉坏条目、也会丢未知字段，用它做「读-改-写」
     等于管理界面点一次开关就把用户手写的配置抹掉。`toPrettyString` 自己序列化是因为
     Android `JSONObject` 底层 HashMap，`toString(2)` 每次进程键序都不同。
  3. **先落 APK 再写 config**（反了会留下「配置有、文件无」的条目，每次启动都打
     `apk missing`）；导入失败要同时删临时文件与 APK。`removeModule` 还要清
     `lib/<id>` 与 `odex/<id>`，否则同 id 重装可能命中旧 dex 优化产物。
- **`app` 必须显式 `implementation project(':Bcore:box-xposed')`**：box-client 对它是
  `implementation`、不传递。
- **`config.json` 损坏时管理界面弹框而不是显示空列表**：空列表会诱导用户重新导入，
  把原来的配置覆盖掉。`refreshModules()` 用 `configErrorDialogShowing` 防 `onResume`
  重复叠加弹框。

---

## 4. native 侧（`Bcore/box-native/src/main/jni/`）

CMake 里源文件是**显式列举**的（`CMakeLists.txt` 的 `BOX_HOOK_SOURCES` / `BOX_IO_SOURCES` /
`BOX_HIDE_SOURCES` / `BOX_SYSCALL_SOURCES` / `BOX_CRC_SOURCES` / `BOX_LINK_SOURCES` / `BOX_PRELOAD_SOURCES`）。
**新增 .cpp 必须同步改 CMake，否则链接期 undefined。**

产物：
- `libvmpreload.so` = hook + io + hide + syscall + crc + link + preload 全量（LD_PRELOAD 进访客原生进程）。
- `libvmcore.so` = 只有 `vmcore.cpp`（JNI 入口）+ lsplant；通过 `DT_NEEDED` 依赖 vmpreload。

### 4.1 preload 框架（`preload.cpp`）

- `register_builtin_modules()` 注册 **4 个模块**，**priority 决定顺序**：
  `link`=0、`hide`=100、`io`=200、`syscall`=300。
  （`hide` 那行原来的 `//会有严重问题` 已删：那个注释说的是**旧版 hide 无条件改写内存视图**
  —— 相邻 VMA 合并 + 内存段换匿名页，见 §4.4 的重构。）
  `link` 排最前是因为 hide / io / syscall 都必须在拿到 clientconfig（目录前缀、隐藏名单）
  之后才能正确初始化；link 下发隐藏名单时只往 hide 的原子槽里写函数指针，
  hide 无论何时装 read hook 都认这份。
  `crc`=400 那行在 `:78` **被注释掉了**（`6f692e0` 起）：crc 代码仍编译进
  `libvmpreload.so`（CMake 的 `BOX_CRC_SOURCES` 7 个 .cpp 一个没少），但**不初始化**。
  → 要重新启用 crc，取消注释那一行即可；调试「crc 是否是崩溃主因」也用这一行做二分。
- `run()`(:92)：`InstallOnce` 语义的 `has_run()`(:60) 保护 → 按 priority 稳定排序 → 逐个调用。
- 入口 `vm_preload_init()` 是 `__attribute__((constructor))`，**只由 `BOX_VPID`（唯一引导变量）门控**
  （`is_enabled()` 只读这一个变量，`strtol >= 0` 即启用）。全仓 `getenv` 只剩两处：
  `preload.cpp` 与 `link/link_client.cpp`，读的都是同一个 `box::kVpidEnvName`。
- ⚠️ 代码注释里关于「终止接收者 quit 必须无条件安装」「fatal 模块」的描述是**历史遗留**，
  与实际不符（`fatal/` 目录和 quit 已在 `0.7.66` / `0.7.80-W` 删除）。
- registry / mutex 放在堆上且**永不析构**：本库被 LD_PRELOAD 进访客进程后，`__cxa_finalize`
  在 fork 出的父子进程里各跑一遍会触发 bionic FORTIFY
  `pthread_mutex_destroy called on a destroyed mutex` → 访客退出码 134。

### 4.2 `hook/` 机制层（与业务无关的 hook 基础设施）

| 文件 | 内容 |
|---|---|
| `hook/hook_slot.h` | `HookSlot<Fn>`：`publish(trampoline)` / `get()`，**单个 `std::atomic<Fn>`**（不再用「bool 已发布 + 指针」两变量，否则读者能读到 available 却拿到空指针）；`publish` 用 CAS 只认第一次（PLT 后端按 ELF 重复回调）；未发布时 `get()` 返回 nullptr，调用方走裸 syscall |
| `hook/hook_once.h` | `InstallOnce`：`begin()`/`finish()`/`done()`/`started()`。区别于 `std::call_once`：允许「正在安装」与「已完成」区分，安装期重入不会死锁 |
| `hook/hook_config.h` | **唯一的后端开关**：`config::kInlineFramework`（`kNone`/`kDobby`/`kShadowhook` 单选）+ `config::kPltFramework`（`kNone`/`kBytehook`）+ `kPltScopeAll`，见 §4.2.1 |
| `hook/hook_backend.{h,cpp}` | **后端分发器**：`install(HookInstall)` 按 `force_inline` / 常量决定走哪条腿；**PLT 优先、inline 兜底**（`force_inline` 只走 inline；普通符号只走 PLT，PLT 未起来才回退 inline）。`HookInstall{symbol,callee,target,replacement,publish,context,force_inline}`（**7 个字段**；`inline_already_installed` 已删除，改由分发器内部的 `g_inline_patched` 精确记录谁补过入口），`InstallResult{installed,inline_installed,plt_patched,plt_registered,duplicate,conflict,published}`（后三个见 §5.2.1，`duplicate`/`conflict` 无生产者）。配置查询：`uses_inline_hook()` / `uses_plt_hook()` / `uses_both_legs()` / `plt_scope_all()` / `inline_backend_name()` / `plt_backend_name()` / `backend_name()` / `force_inline_framework()` |
| `hook/dobby/dobby_backend.{h,cpp}` | **inline 后端 A**：`trampoline_patch_size` / `has_room_for_patch` / `dobby_install`（补丁空间检查、无 trampoline 回滚） |
| `hook/shadowhook/shadowhook_backend.{h,cpp}` | **inline 后端 B**：`shadowhook_prepare`（`shadowhook_init(MULTI)`，call_once）/ `shadowhook_ready` / `shadowhook_install`（`shadowhook_hook_func_addr_2` + `SHADOWHOOK_HOOK_WITH_MULTI_MODE`；按 errno 分类打日志：island 耗尽 40/41/42、DUP 20/36、MODE_CONFLICT 43） |
| `hook/bytehook/bytehook_backend.{h,cpp}` | **PLT/GOT 后端**：`shadowhook_prepare()` + `bytehook_init(MANUAL)` + `bytehook_hook_partial(all)` 长期任务，见 §4.2.1 |
| `hook/self_libraries.h` | `is_self_library(basename)` 转发到 `box::config::is_self_library()`：名单的唯一存放点是 `config/framework_config`（宿主下发），被 `syscall_scan.cpp` 的 `is_injected_library_name()`、`hide/phdr_hider.cpp` 的 `needs_disguise()`、PLT 腿的 `bytehook_add_ignore` 共用 |
| `hook/libc/libc_hook.{h,cpp}` | `Installer`：`dlopen("libc.so")`+`dlsym`、函数过短放弃、无 trampoline 回滚。纯 inline 配置下**同地址去重**（arm64 上 `stat64`/`creat64`/`scandir64` 常与基础符号同地址，重复补丁会失败）；有 PLT 腿时原样放行（别名对应不同 GOT 槽，必须逐个装）。业务侧只写 `HookSpec` 表 |

#### 4.2.1 hook 后端：三个后端，两个互相独立的槽位

**没有构建参数**。Dobby / ByteHook / ShadowHook 三个库**无条件**编译并链接进
`libvmpreload.so`；谁真的下 hook 由 `hook/hook_config.h` 的常量决定：

```cpp
namespace box::hook::config {
enum class InlineFramework { kNone, kDobby, kShadowhook };  // 单选
enum class PltFramework    { kNone, kBytehook };            // 单选
inline constexpr InlineFramework kInlineFramework = InlineFramework::kNone;    // 当前值（cad1ab5）
inline constexpr PltFramework    kPltFramework    = PltFramework::kBytehook;   // 当前值
inline constexpr bool            kPltScopeAll     = true;  // 当前值: 全部 ELF
}
```

⚠️ **这三个值改过三次，读任何旧笔记前先看 `hook_config.h` 本身**：
`f87b56b`(0.8.7) 初始 `kNone`+`kBytehook`；`9afba2c`(0.8.8) 改成 `kDobby`+`kNone`；
`23e2ec5`(0.8.9) 改成 `kShadowhook`+`kBytehook`；`6f692e0`(0.8.10) 又改回 **`kNone`+`kBytehook`**（当前）。
也就是说：**现在普通路线上没有任何 inline hook**，只有 `force_inline` 点退回 Dobby；
`g_inline_patched` 现在只装那三个点（mprotect / dl_iterate_phdr / __loader_dl_iterate_phdr），
历史笔记里「100 个符号都走 inline 撑爆 64 槽」的场景在当前配置下不复现。

**为什么 inline 是单选枚举而不是两个 bool**：Dobby 与 ShadowHook 做的事完全重叠 ——
都改写同一个函数入口的头几个字节跳进替换实现，两条同时开只会互相覆盖对方的补丁
（后装的那个看到入口已是跳转指令，要么失败要么把前者的 trampoline 写坏）。因此是
「inline 槽位选一个实现」，**不是**「两个独立开关」。

`hook/hook_backend.h` 把它们包装成 `uses_inline_hook()` / `uses_plt_hook()` /
`uses_both_legs()` / `plt_scope_all()` / `inline_backend_name()` /
`plt_backend_name()` / `backend_name()` / `force_inline_framework()`，业务层只读这几个函数。

| 配置 | 行为 |
|---|---|
| `kInlineFramework=kNone` + `kPltFramework=kNone` | 什么都不装 |
| `kInlineFramework=kDobby`，PLT=`kNone` | 老的 dobby 行为：进程级全拦截，改系统库代码页 |
| `kInlineFramework=kShadowhook`，PLT=`kNone` | 同上，换 ShadowHook：arm64 入口只写 4 字节，短函数也能打（`has_room_for_patch` 的 12/16 字节限制消失），但受 island 池上限（4KB 页约 256 点/ELF）约束 |
| PLT=`kBytehook`，inline=`kNone`（**当前默认**，`6f692e0` 起） | 不改代码字节，只改 GOT 槽；普通符号一律只装 PLT；拦不住库内直接调用与 dlsym 指针；`force_inline` 点退回 Dobby |
| inline 非 none + PLT=`kBytehook`（历史配置，0.8.9 用过） | **PLT 为主、inline 兜底**：普通符号只装 PLT，**不再**两条腿全量叠加；inline 只用于 `force_inline` 点，以及 PLT 腿未就绪（`bytehook_prepare` 失败 / 模式冲突 / 任务登记失败）时整张表回退 |

**「PLT 优先」的含义（`6f692e0` 起）**：`install()` 的顺序是
① `force_inline` → 只走 inline、直接返回；② 普通符号 → 先装 PLT，`plt_registered`
为真即返回；③ 只有 PLT 未配置或登记失败，才落到 inline 兜底。旧行为（每个符号都
inline + PLT）会让 io 那 ~100 个符号逐段改写 libc 代码页并吃掉 island 池（每 ELF
约 256 点），而 PLT 已覆盖「访客 so 经 GOT 调用」的绝大多数场景。
**代价**：libc 内部直接调用（`readdir`→`getdents64`、`system`/`popen`→`execve`）与
dlsym 函数指针不再被自动覆盖，必须由调用方标 `force_inline`。

**force_inline 的保底**：`execve` / `mprotect` / `__loader_dl_iterate_phdr` 三处必须
进程级生效。inline 槽位为 `kNone` 时，这类安装会退回 **Dobby**（
`force_inline_framework()`），不是静默跳过 —— 静默跳过的后果是路径翻译和反检测悄悄失效，
比多载入一份 Dobby 糟得多。这也解释了为什么纯 PLT 配置下日志里仍会出现 libdobby.so。

**为什么不做成构建参数**：三个库（Dobby / ByteHook / ShadowHook）都无条件编译链接，
`hook_config.h` 只决定哪条腿真的下 hook；`io/exec_shim` 的解包清单同理不参数化（清单来自
宿主下发的 `box::config` shim 表）。参数化后 Gradle 属性与 CMake 缓存一旦不同步，就会出现
「链接了却没解包」或「解包了却没链接」——这类失败只在访客进程里炸（`exit 127`），排查成本
远高于收益；三个库都是 prefab AAR，打包成本一次性付出，关掉某条腿只省几十毫秒初始化。

**依赖**：`com.bytedance:bytehook:1.1.2` + `com.bytedance.android:shadowhook:2.0.1`
（AAR prefab，目标名 `bytehook::bytehook` / `shadowhook::shadowhook`），在
`Bcore/box-native/build.gradle` 里无条件声明。CMake 里 `find_package` 两者都要显式写 ——
两个 AAR 的 `prefab.json` 的 `dependencies` 都是空数组，`find_package(bytehook)` 不会带出
shadowhook。**不能** `add_subdirectory` 编源码：两者 CMakeLists 都要求
`cmake_minimum_required(VERSION 4.0.2)`（本项目 3.22.1）且用 `-Weverything -Werror`。

**打包坑（必须保留的 `pickFirsts`）**：这两个 AAR 把同一个 ELF 装了两份 ——
`jni/<abi>/lib{bytehook,shadowhook}.so`（strip 过）和
`prefab/modules/<mod>/libs/android.<abi>/*.so`（带 debug_info、未 strip），两者 BuildID 相同。
box-native 开了 `prefab = true` 且 `vmpreload` 通过 prefab 目标链接，AGP 的
`copyDebugJniLibsProjectOnly` 会把 prefab 那一份复制进 `library_jni`，宿主 app 合并时
就与 AAR 自带 `jni/` 目录撞成 `2 files found with path 'lib/arm64-v8a/lib….so'`。
因此 `app/build.gradle` 的 `packagingOptions.jniLibs` 里必须同时 pickFirst
`**/libbytehook.so` 与 `**/libshadowhook.so`（写法和 `libc++_shared.so` 一样用 `.add()`，
AGP 9 的 `pickFirsts` 是只读 Set 属性无 setter）。**不要**改用 `packaging { excludes }`
删掉 `jni/` 那一份：prefab 副本在 `library_jni` 里、由 CMake 运行时依赖决定是否入包，
exclude 掉 AAR 的 `jni/` 在未开 prefab 的变体里会把 so 彻底弄丢。
（ShadowHook AAR 还额外带一个 `libshadowhook_nothing.so` 空壳，prefab 里没有对应项，不冲突。
**这个空壳不能删**：libshadowhook 在 `sh_linker_init()` 末尾按名 `dlopen` 它来触发
linker 的 soinfo 布局扫描，拿不到就 `init-errno 12` 整条初始化失败、PLT 腿全灭 ——
详见 §5.5-16。）

**新增任何注入库时只改一处**：`Bcore/src/main/java/xin/micro/blackbox/server/link/LinkEncapsulation.java`
的四份名单 —— `HIDDEN_LIBRARIES`（短名）/ `SELF_LIBRARIES`（so 全名）/ `SHIM_LIBRARIES`
（so 全名，exec 解包到 `/files/.shim/`）/ `OWNED_DIRECTORIES`（目录子串）。
它们在子进程注册时随回包下发，native 侧统一落在
`config/framework_config.{h,cpp}` 的不可变快照里（见 §4.7 的「框架名单」）。
`libbytehook.so` 的 `DT_NEEDED` 含 `libshadowhook.so`，两个必须落在同一目录，否则访客
`LD_PRELOAD` 解析依赖失败 → `exit 127`。

**为什么用 MANUAL 而不是 AUTOMATIC**：AUTOMATIC 模式下 GOT 里写的是 hub trampoline，
每个替换函数必须 `BYTEHOOK_STACK_SCOPE()` + `BYTEHOOK_CALL_PREV` 走它自己的 per-thread 帧栈
（上限 16 帧），与本项目「从 `HookSlot` 取原始地址转发」的模型不兼容，帧栈满就 abort。
MANUAL 下 GOT 直接写 `new_func`，`get_prev_func`/`pop_stack` 会 abort，原始实现只能从
hooked 回调（`status_code == ORIG_ADDR`）拿 —— 但本实现改用**调用方 dlsym 的结果**，更可靠
（GOT 旧值取决于链接器解析顺序，还可能被别的框架先改过）。

**为什么 ShadowHook inline 后端固定用 MULTI 模式**（`SHADOWHOOK_HOOK_WITH_MULTI_MODE`）：
- SHARED（`shadowhook_init` 的默认值）要求每个替换函数在返回前执行
  `SHADOWHOOK_POP_STACK()` / `SHADOWHOOK_STACK_SCOPE()` 清理自己的 per-thread 帧栈。本项目
  的 `hooked_*` 统一通过 `HookSlot` 取原始地址转发（`io/hook_call.h` 的 `pick_original` /
  `dispatch`），不会调这些宏 —— 漏调的后果是**替换实现只生效一次**，之后 hub 判定重入并
  直接走真实函数，静默失效，比直接报错更难查。
- MULTI 不要求清栈，且能与进程里其它框架的 shared/multi 代理共存；代价是不再自动防循环
  递归，而本项目本来就用 `HookSlot` 转发原函数，不依赖它的重入保护。
- UNIQUE 不用：同一地址只能 hook 一次、不能与 shared/multi 共存，在「别人也可能 hook」的
  宿主进程里太容易 `MODE_CONFLICT`。

**`shadowhook_init` 只认第一次**：同进程重复调用直接返回第一次的结果。因此 ByteHook 后端
（它需要 ShadowHook 的 dl-init 监视）与 shadowhook inline 后端共用
`box::hook::shadowhook_prepare()` 的同一个 `call_once`，谁先调谁完成，安全。安装时**显式**
带 `SHADOWHOOK_HOOK_WITH_MULTI_MODE`，所以即使进程里有人先把默认模式 init 成 SHARED，我们的
安装仍然走 MULTI。安装成功后 `orig_addr` 为空说明代理链没建立（转发会打到替换实现自己身上
→ 无限递归），此时立刻 `shadowhook_unhook(stub)` 回滚并返回失败。

**island 池上限**：ShadowHook 在 arm64 上只在函数入口写一条 4 字节相对跳转，二级绝对跳转放
island 内存池。池按 ELF 分配，4KB 页约 256 个 hook 点、16KB 页约 1024 个；耗尽时安装失败并
返回 errno 40/41/42（`HOOK_ISLAND_{EXIT,ENTER,REWRITE}`）。这时调用方应降级到 PLT 腿或放弃该点
——它是库的容量上限，不是配置错误。好处是**短函数也能打**（不受 Dobby 的 12/16 字节
`has_room_for_patch` 限制）。

**`force_inline` 的使用点（PLT 腿覆盖不到）**：`syscall/hooks/mprotect.cpp:158`（授可执行权限的调用
可能来自任何 ELF）、`hide/phdr_hider.cpp:194`（`dl_iterate_phdr`）与 `:228`
（`__loader_dl_iterate_phdr`，`callee = "ld-android.so"`，符号在 linker 里不在 libc 里）。
同类落地还在时若 inline 腿成功，**不能**把 dlsym 地址当原始实现发布 —— 入口已被改成跳替换实现，
会无限递归。

⚠️ **`io/io_install.cpp` 里现在一条 `force_inline` 都没有**：`getdents64`（`:70`）与
`execve`（`:166`）都被 `6f692e0` 改成了 `false`。后果要知道：`readdir` → `getdents64` 与
`system`/`popen` → `execve` 的 libc 内部直接调用**不再被自动覆盖**，只有访客 so 走 GOT 的调用会被拦。
原因是这两条在纯 PLT 配置下走 inline 会把 libc 代码页改成 rwxp（见 §5.5-4.1 的页权限问题），
代价与收益不对称。要恢复时把那一处改回 `true` 即可，但要同时确认 `restore_code_pages_strict()` 生效。

**`install()` 的判定（`hook_backend.cpp`，`6f692e0` 起）**：
- `force_inline`：`apply_inline(force_inline_framework(), ...)`，不碰 PLT；
- 普通符号：`uses_plt_hook()` 就 `install_plt()`，`plt_registered` 为真直接返回；
- 否则（PLT 未配置 / 登记失败）才 `apply_inline(config::kInlineFramework, ...)`。
`entry_rewritten = already_patched || (inline 腿开着 && !record_complete)`，为真时清空
`publish`（不再含 `entry_may_be_rewritten(outcome)` 那一项 —— 普通符号根本不走 inline）。
「PLT 退回 inline」的 LOGW 用 `g_plt_fallback_logged` 只打一次，否则 io 表 ~100 条会刷屏。
若日后改成「同一次安装里两条腿都落地」，顺序上必须 inline 先行、且 PLT 不得发布 dlsym
入口：`HookSlot::publish` 只认第一次，先发布入口地址会让 inline 的 trampoline 永远写不进
槽 → 自递归。当前 PLT 优先的写法天然满足这条，因为两条腿不会在同一次安装里都生效。

**`InlineOutcome`：把「装没装上」和「入口是不是原始字节」分开**（`hook_backend.h`）：
`kFailed`（入口仍是原始字节）/ `kInstalled`（本次补上，已发布原始实现）/ `kAlreadyHooked`
（入口已是改写状态、链上是我们自己，比如别名符号装了同一入口）/ `kHookedByOther`（入口已是
改写状态但不是我们改的）。配套 `entry_may_be_rewritten(outcome)` = `outcome != kFailed`。
**不要把它退回成 `bool`**：旧接口把「库报错」和「同一入口已装过、这次没拿到转发目标」混成
同一个 `false`，`install()` 于是认为入口未改写，转头让 PLT 腿 `publish(dlsym 入口)` ——
替换实现转发即跳回自己，无限递归（0.8.10 冷启动 SIGSEGV 的实测成因，见 §8）。各后端归约：
ShadowHook 的 `HOOK_DUP`/`DUP`/`HOOK_MULTI_DUP`/`MODE_CONFLICT` 与「`orig_addr == target`
（入口被原样回填）」一律 → `kHookedByOther`（DUP 只说明「入口已有代理」，无法证明链上那层
就是我们自己的替换实现，所以不能让 `force_inline` 点据此跳过保底路径；真属于我们自己的重复
安装由分发器的补丁记录判定为 `kAlreadyHooked`）；Dobby 的 `original == request.target` →
`DobbyDestroy` + `kHookedByOther`；`bytehook_install()` 兜底拒绝 `target == replacement` 的发布。

**`g_inline_patched`：谁补过入口，由分发器自己记**（`hook_backend.cpp` 的匿名命名空间）。
现为**定长开地址哈希**：`constexpr size_t kInlinePatchCapacity = 1024`（必须是 2 的幂）、
`constexpr size_t kInlineProbeLimit = 64`、`std::atomic<void *> g_inline_patched[1024]`
（槽里直接存地址，`nullptr` = 空槽，从不删除），哈希为
`value = (uintptr_t)target >> 2; value ^= value >> 17; value *= 0x9e3779b97f4a7c15ULL;
index = (value >> 40) & 1023`。`was_inline_patched()` 线性探测，遇空槽即可判定不存在；
`mark_inline_patched()` 用 `compare_exchange_strong(nullptr → target)` 抢槽。
理由：「这个入口补过没有」**不能**从配置推断 —— 纯 PLT 配置下 `force_inline` 的安装点仍会用
Dobby 真补几个地址；反过来 `libc::Installer::resolve()` 的「同地址别名」也只是「别重复打补丁」
的提示。两者混淆的后果很实在：把补过的判成没补 → 对同一入口再补一次（DUP / 代理链）；把没补过的
判成补过 → 把 dlsym 得到的入口当原始实现发布出去，替换实现转发时又跳回自己，无限递归。

**为什么从「64 槽定长数组」改成哈希（0.8.10 修的事故）**：旧版是 64 槽数组 + `g_inline_patch_reserved`
计数器，注释断言「force_inline 点是个位数，64 足够；记满只是重复尝试一次补丁」。实际配置
`kInlineFramework = kShadowhook` + `kPltFramework = kBytehook` 时，仅 `io/io_install.cpp` 一张表
就有 ~100 个符号，64 槽必然溢出；而「记不住」的真实后果不是「重复补一次」，而是 PLT 腿发布入口
地址 → `hooked_pread` 从 `g_pread` 拿到自己 → 512 帧后 sp 撞 guard page（SEGV_ACCERR）。
现在的降级：探测链用尽时 `g_inline_record_complete.exchange(false)`（单调不可逆）+ 一条 LOGW，
此后 `install()` 一律按「入口可能已改写」处理（不发布原始实现，转发退回裸 syscall）。
**不要再加回「记满就静默 return」**——那正是这次崩溃的成因。

**`HookInstall::inline_already_installed` 已删除**。它只能表达「这是别名」，表达不了「上次真的
补成功了」，据此跳过会让失败过的补丁永不重试。现在 `install()` 无条件地在
`inline_framework != kNone && !already_patched` 时尝试 inline（已补过的地址直接归为
`kAlreadyHooked`，不再重试）；`libc::Installer::Resolved` 于是只剩 `address` 一个字段，
`resolve()` 在纯 inline 配置下拒绝重复地址（`return {}`），有 PLT 腿时原样放行
（`seen_` 只用来判重，不再传递任何提示）。

**已知行为**：`bytehook_add_ignore` 只有返回 0 才算成功（非 0 都是 IGNORE=25）；传 basename
即可，64 位上 `bh_linker_elf_is_match` 对不含 `/` 的名字用 `ends_with`，同一份库解包到不同
目录会被一起忽略。`bh_task_check_pre_hook` 在「callee 名字解析不到导出地址」时会把整个
task 丢掉（一个 GOT 都不改），所以后端在「有候选调用者但 0 修改」时会去掉 callee 限定重试一次。

### 4.3 `io/` 路径重定向（24 个 .cpp / 16 个 .h / 100 个 libc 符号）

入口：`io_hook.h` 的 `init_file_redirect_hooks()` / `preload_init()`；装表在
`io_install.cpp:25` 的 `const HookSpec kPathHooks[]`（**100 条 `make_hook_spec`**），
`install_all_hooks()`(:194) 交给 `libc::Installer::install()`，`preload_init()` 在 `:236`。

**文件责任划分（0.8.5-W 重构后）**

| 文件 | 责任 |
|---|---|
| `io_hook.h` | 公共入口 `init_file_redirect_hooks()` / `preload_init()` |
| `io_install.cpp` | 100 项 `kPathHooks[]` + `Installer` + `preload_init()`（不读任何环境变量，配置由 link 提前写进快照） |
| `io_types.h` / `io_state.{h,cpp}` / `io_hooks.h` | 函数 typedef / 100 个 `HookSlot<T> g_xxx` / `hooked_*` 声明 |
| `hook_call.h` | `pick_original(slot...)` 取第一个已发布 trampoline；`dispatch(original, fallback, args...)` 统一「有 trampoline 走 trampoline，否则裸 syscall」 |
| `redirect.h` + `redirect.cpp` | 配置与快照发布（`kPathHooks` 之外的唯一可变状态）、thread_local `PathArena`（8 槽 × PATH_MAX）、`apply_redirect{,_into,_buf}` / `redirect_at_path{,_buf}` / `reverse_redirect_into` / `is_virtual_path` |
| `redirect_map.{h,cpp}` | **纯函数**：`map_guest_path` / `path_is_virtual_under` / `reverse_map_path`，与 `box-share/.../PathRedirect.java` 一一对应 |
| `path_util.{h,cpp}` | `resolve_at_path_into`（dirfd + 相对路径 → guest 绝对路径，走 `/proc/self/fd/%d`）、`take_open_mode`、`open_flags_from_fopen_mode`、`fallback_realpath` |
| `open_filter.{h,cpp}` | crc 模块用的 open 专属路径替换钩子（只被 open 家族的 7 个入口调用） |
| `view_filter.{h,cpp}` | crc 用的 fd/路径身份修正（见 §4.6）；唯一注册者是 crc，crc 已注册 → 四个过滤器生效 |
| `path_trace.{h,cpp}` | 诊断用映射轨迹：由代码调用 `set_path_trace_enabled(true)` 打开，写 `<internal_prefix>/path_trace.log`；关闭时零开销（一次原子读），`.bss` 缓冲靠 `g_scratch_busy` 单飞 |
| `syscall_util.{h,cpp}` | ~55 个 `sys_*` 裸 syscall 兜底 |
| `exec_util.{h,cpp}` | shebang / ELF 魔数 / `DT_RUNPATH` 探测 |
| `exec_shim.{h,cpp}` | `resolve_guest_shim`：定位或从 APK 解包 `libvmpreload.so`，产出 `ShimPaths{library,directory}` |
| `exec_env.{h,cpp}` | `build_exec_env(ExecEnvRequest)`：RUNPATH→`LD_LIBRARY_PATH`、映射调用方 `LD_*`、注入 `BOX_*`，返回最终 envp |
| `hooks_exec.cpp` | 只剩 `prepare_exec_hook()` + `hooked_execve` 编排 + argv 展开 + 失败轨迹 |
| `hooks_{open,stat,dir,link,meta,fs,perm,temp,mnt,cwd,xattr}.cpp` | 各类 libc 包装，统一「映射 → dispatch」两行式 |

**arm64 符号可用性（踩过，必读）**
- `libc.map.txt` 里标 `# arm x86` 的符号在 arm64 **不导出**（`generate-version-script.py` 的
  `has_arch_tags()`：tag 里出现任一 arch 名即视为受限）。典型：`__openat`、`__open`、`__getcwd`、
  `__fstatfs64`。**别加进安装表**，只会得到一条 `dlsym ... failed` 的 LOGW。
- bionic 的 `open`/`openat`/`__open_2`/`__openat_2` 内部都落到 `__openat`（内部符号），
  所以只能 hook `__open_2` / `__openat_2`（introduced-arm64 = 21）。
- arm64 **不存在**（不要再找）：`execveat`、`name_to_handle_at`、`open_by_handle_at`、`fchmodat2`、
  `faccessat2`、`openat2`、`shm_open`、`statmount`/`open_tree`/`move_mount`、`euidaccess`。
- **不需要单独 hook**：`posix_spawn*`/`system`/`popen`（都走 execve）、`fexecve`（execve(FdPath)）、
  `tempnam`/`tmpnam`/`tmpfile`（内部走 mktemp/mkstemp/open）、`glob`/`fts_*`/`ftw`/`nftw`/`ftok`
  （内部走 opendir/stat/open）、`dlopen`（linker 用裸 open，hook 不到）。

**实现要点**
- 每个 hook 本体只有两件事：映射路径、`dispatch`。新增 hook 照抄 `hooks_fs.cpp` 的形状，
  不要重写 `if (original)` / `else sys_*` 分支。
- `apply_redirect`（`redirect.cpp`，std::string 版）被 stat/access/xattr/chmod 等大量入口共用，
  **不能**在里面塞「同一路径换一份内容」的逻辑；那类需求走 `open_filter.h` 的
  `set_open_path_filter`（只被 open 家族调用）。三个入口实体在 `:159`（`apply_redirect_into`）与
  `:236`（`apply_redirect_buf`），`PathArena` 在 `:29`、`thread_local g_path_arena` 在 `:34`。
- 三个入口按分配语义分工：`apply_redirect_into`（调用方缓冲）/ `apply_redirect_buf`（线程局部槽，
  vfork 安全）/ `apply_redirect`（std::string，**禁止 vfork**）。`AtPath::original` 不能删 ——
  `storage` 为空时 `path()` 返回它。
- 映射规则只有两份真源：`redirect_map.cpp` 与 `PathRedirect.java`。**改一边必须改另一边**。
- `hooks_temp.cpp`：mktemp 家族模板在 libc 内部被反复重试，必须**进入 libc 前**换成真实路径；
  调用后用 `commit()` **等长**拷回调用方模板缓冲（缓冲长度未知，绝不能整串覆盖）。
- `hooks_mnt.cpp`：mount 的 source 与 quotactl 的 special **只在绝对路径时**才映射
  （"none"/tmpfs/设备名不是路径）。
- **兜底一律走裸 syscall**（`syscall_util.{h,cpp}`，~55 个 `sys_*`）：chown 家族→`sys_fchownat`、
  utime 家族→`sys_utimensat`、`statvfs` 由 `sys_statfs` 逐字段转换且要**清掉 `f_flags` 的私有
  ST_VALID=0x0020**、`scandir`→自实现 `scandir_at()`（`sys_openat`+`fdopendir`+`readdir`，
  目录项按 `(d_reclen+3)&~3` 复制，不能调被 hook 的 opendir）。
  原因：这些 libc 函数正在被 inline hook，trampoline 未发布时再调同名 libc 会**重入 hook 本体**。
- 没有裸 syscall 可降级的符号（`pathconf`）在 trampoline 缺失时明确返回 `ENOSYS`，不要假装成功。
- 栈上残留：**已清零**，全部走 `thread_local`（见 §5.4）。

**execve（最危险的一段）**
- `hooked_execve`（`hooks_exec.cpp:211`）用 `g_argv_busy.exchange(true)` 抢 `ArgvScratch g_argv`，
  抢不到就原样 `sys_execve` 退回；出口 `finish()` **先 `store(false)` 再 `exec_final`**
  （成功的 execve 不返回，vfork 父进程必须看到标志已清）。
- `ArgvScratch`（`final_argv`/`source`/`mapped_program`/`mapped_interpreter`）与 `EnvScratch`
  （`exec_env.cpp`，约 60KB）**全部放 `.bss`**。不要再往栈上加 `PATH_MAX` 数组。
- 三件内核/链接器提前消费、必须在这里处理的事：shebang 解释器路径、ELF `DT_RUNPATH`→`LD_LIBRARY_PATH`、
  SELinux（用 `linker64 PROGRAM ARGS` 代跑，`kSystemLinkerPath = "/system/bin/linker64"`）。
- 下发环境变量：**只剩一个 `BOX_VPID=<n>`**（值取自 `RedirectSnapshot.vpid`，即父进程的
  vpid；链接注入机制 `LD_LIBRARY_PATH`/`LD_PRELOAD` 仍在），`kInjectedEnvEntries = 4`。
  调用方 envp 里旧的 `BOX_VPID` 会被丢弃（bionic `getenv` 取第一个匹配项，不丢旧值会盖住
  新值）。`build_exec_env` 返回 nullptr 表示溢出/不可用，调用方沿用原 envp 并记一条
  `env-overflow` 轨迹。
- 失败轨迹：`<internal_prefix>/exec_trace.log`，限 200 行（`kTraceLineLimit`），只用 `write(2)`。

### 4.4 `hide/`（反检测的“视图层”）

**总原则：hide 只改“别人看到的视图”，绝不碰真实内存布局。** 任何会改变映射拓扑（VMA 数量、
边界、文件后备）的动作都属于“破坏性隐藏”，默认关闭 —— 因为这类动作会让所有按 maps 工作
的扫描器（GameGuardian 扫 A 内存、Frida 枚举模块、Unity 的 allocator 自检）看到**自相矛盾**
的地址空间。历史上 `preload.cpp` 里那行 `//会有严重问题` 说的就是这个。

- **策略层 `hide_policy.{h,cpp}`（所有 hide 行为的唯一开关）**：7 个位，`uint32_t` 掩码。
  | 位 | 名称 | 默认 | 作用 |
  |---|---|---|---|
  | `1u<<0` | `kHideMapsFilter` | **开** | maps 行过滤（隐藏 lib 名单，link 下发） |
  | `1u<<1` | `kHideMapsMerge` | **关** | 相邻 VMA 合并（改写分区拓扑） |
  | `1u<<2` | `kHideMapsCrossProcess` | **关** | 对 `/proc/<pid>/maps`（非 self）也过滤 |
  | `1u<<3` | `kHideMemoryReplace` | **关** | 内存段换匿名页（`mremap` 覆盖活映射） |
  | `1u<<4` | `kHideModuleDisguise` | **开** | `dl_iterate_phdr` 把路径改成 `/apex/...` |
  | `1u<<5` | `kHideFakeProp` | **开** | 6 个 `__system_property_*` 伪造 |
  | `1u<<6` | `kHideFakeBuild` | **开** | JNI 覆写 `android.os.Build.*` |

  - `kHideAllFeatures`（全 7 位）；`kMinimalHideFeatures = kHideMapsFilter`；
    `kDefaultHideFeatures = MapsFilter|ModuleDisguise|FakeProp|FakeBuild`（**不含 cross-process**：
    读别人进程 maps 的基本只有内存扫描器，动它等于直接动手打 GameGuardian 的要害）。
  - `normalize()` 强制两条不变量：**没有 maps-filter 就没有 merge/mem-replace**（过滤器都没了就
    谈不上“隐藏后修复视图”）；**开 merge 必带 cross-process**（合并本来就是给跨进程扫描器看的）。
  - **只有一个入口**：`set_hide_features(uint32_t)`（JNI `VMCore.setHideFeatures` → link service
    按 vpid 下发）。`apply_hide_environment()` 只落定编译期默认策略，不读任何环境变量；
    名字/别名表、spec 解析器、`parse_hide_features` / `hide_feature_name` 已随 env 依赖一起删除。
    `hide_features_to_string()` 只用于日志。
  - 运行期入口：`VMCore.setHideFeatures(int)` / `VMCore.getHideFeatures()`（JNI →
    `set_hide_features`，改完立刻重跑自检）。已经装上的 hook **不会卸载**，关掉只是让回调里
    不再改写。
  - 策略下发：由 link service 按 vpid 下发，exec 链上不再有任何 hide 相关变量。

- `map_hider`：hook libc `read`（+ `close`/`lseek` 维护 fd 缓存），对 `/proc/self/maps`、
  `/proc/self/task/<tid>/maps`、`/proc/<pid>/maps` 的**读取结果**做行过滤 / 相邻 VMA 合并。
  对外挂点：`set_maps_line_filter` / `set_read_sink`（crc 用）/ `set_fd_close_sink` /
  `has_map_read_hook` / `has_fd_close_hook` / `verify_map_view` / `set_map_hider_enabled`。
  - 过滤器在 read **热路径**上 → 必须无锁、不阻塞、不可再调 libc `read`。
  - **fail-open 是硬要求**：`handle_line` 包在 `handle_line_guarded` 的 try/catch 里，转换失败
    就把该 fd 标成 `broken` 并把原始字节原样交回（`mark_broken` 只 `LOGW` 一次）。宁可漏隐藏，
    也不能让调用方少拿到字节 —— 少字节会让解析器读到半行/错位的 maps。
  - **关掉之后也要把欠的字节交完**：`g_enabled == false`（`set_map_hider_enabled(false)`，link 自检
    失败或 `setHideFeatures` 关掉时）不能直接 `passthrough_read` —— 那条 fd 的 `out`/`raw` 里可能还压着
    已经从内核读走、尚未交给调用方的字节，直接透传会让调用方从当前内核偏移继续读，这些字节就永久
    缺失（又是“maps 少一段”）。改走 `drain_or_passthrough()`：锁外 `classify_fd` 确认 fd 还是同一种
    maps 文件（防 dup2/close_range 换掉后的残留文本污染上层数据）→ 锁内 `collapse_output()`
    （`flush_pending_verbatim` + 把 `raw` 尾巴并进 `out`）→ 吐出剩余字节。交完之后**只 CAS 清自己
    那一格、不 delete**：别的线程可能已取到这个裸指针在锁外读 `stream->smaps`，立即释放就是
    use-after-free（同 `hooked_read` 里“fd 被换掉”那条路径的做法）。
  - **`read` 里任何分支都不许返回 0 冒充 EOF**：`hooked_read` 中「读内核期间 fd 被回收」的分支原本
    `return 0`，等于把刚读到的 chunk 吞掉并告诉调用方文件结束，扫描器会把只读了一半的 maps 当完整
    文件 —— 现在改成把 chunk 原样 `memcpy` 出去。同理 `out.erase` 包了 try/catch（失败就 `clear()`，
    字节已经拷出去了）。
  - 被丢弃的行同样要 `flush_pending()`：否则 pending 会留到后面某行才 flush，**输出顺序**就和内核
    顺序不一致（隐藏区间之后的那一行会先于 pending 输出）。注意 `can_merge()` 要求
    `next.start == previous.end`，地址严格相接，所以跨空洞的合并本来就不可能 —— 不要把它当理由。
  - **`pending_raw` 是合并条目的原文回流**：`MapsStream::pending_raw` 累积参与当前合并条目的每一行
    （过滤之后的版本）。合并一旦被策略关掉而某条流里还压着 pending，`pending.prefix` 是首行前缀
    （起始地址）、`pending.end` 已是末行结束地址，拼起来就是内核里不存在的区间。所以收尾必须走
    `flush_pending_by_policy()`（merge 开 → `flush_pending()`；merge 关 → `flush_pending_verbatim()`
    逐行吐原文）。凡是"重置这条流"的地方都必须调 `drop_pending()`（清 `has_pending` + `pending_raw`），
    否则残留原文会在下次 flush 时重复输出 —— 当前 5 处：`handle_line_guarded` catch、`process_lines`
    final catch、`reset_stream`、`hooked_read` 的 kernel_position 不一致重置、`hooked_read` append 失败。
  - 快路径：行过滤器为 null、未开 merge、且该 fd 无转换状态时直接 `passthrough_read`，一次
    `readlinkat` 都不做。改策略时可安全降级（有状态的 fd 走慢路径）。
  - 锁序铁律（注释里写死，别动）：`classify_fd` 用裸 `readlinkat`；`lookup_stream` 不取锁；
    向内核发 `read` 必须在锁外；`release_stream` 的 `delete` 在锁外。否则 ART CMC GC 的
    userfaultfd 缺页路径锁序反转 → `userfaultfd: MOVE ioctl seems unsupported` + SIGBUS。
- **`verify_map_view()` 自检（新增的不变量检查）**：三份快照 —— 原始（hook 外 `syscall(__NR_read)`）
  → hook 视图 → 原始。**invariant：hook 视图里的每个 `start-end` token 必须在那两份原始快照里
  出现过**（被隐藏的行可以不出现，但不许凭空多出）。用两份原始快照是因为 maps 是活视图，两次
  读取之间随时有 mmap/munmap，只看一份会把新加载的模块误判成伪造区间。只在"两份都没有"时才
  `LOGE` 并返回 false。开启 merge 时自动跳过（merge 的设计就是改拓扑）。read 不到 maps 视为
  环境限制 → 返回 true（不因为读不到就把功能关掉）。
  - 调用点：`link/link_hidden.cpp` 的 `set_hidden_libraries()`（行过滤器刚生效、第一次真正改写
    视图的时刻）→ 失败则 `set_map_hider_enabled(false)` 并 `LOGE`；`VMCore.setHideFeatures()`
    改完策略后同样重跑。
- `memory_hider`：把本库目录下的注入库（遍历 `box::config` 的 hidden 表，默认 8 项：vmcore /
  vmpreload / lzma / dobby / lsplant / bytehook / shadowhook / shadowhook_nothing）的内存映射替换为
  匿名映射（`mmap` 匿名 + memcpy + `mprotect` + `mremap(MREMAP_FIXED)`）。**默认关闭**：它让文件
  后备的 exec/data 段变成匿名页，对扫描器就是“凭空多出的 A 区间”，并且与 linker 的 link_map
  记账脱钩（不可 dlclose）。实测长期 `replaced 0`，纯风险无收益。
- `phdr_hider`：hook `dl_iterate_phdr`（优先 libc 符号 → `__loader_dl_iterate_phdr` → 从 libc 入口的
  `b` 解目标），对**外部回调**隐藏本库目录与 `/virtual/cache|system`、`/files/.shim/` 下的模块；
  框架自己的回调（`dladdr` 在宿主库目录内）直通，否则 syscall 模块自己也扫不到访客 so。
  `filtered_callback` 传给回调的 `size` 必须是**复制后的大小**（对方头文件更新会导致回调读越界）。
  - `kHideModuleDisguise` 关 → 直接 `bridge->callback(info, size, data)` 不碰 `dlpi_name`。
- `fake_prop` / `fake_build`：hook 属性读取入口 + JNI `SetStaticObjectField` 覆写
  `android.os.Build.BRAND/MODEL/DEVICE`（JNI 写 final 字段合法）。`hooked_find` 会把**自己造出的**
  `prop_info*` 交给调用方，所以只有 `read_callback` 已接管时才这么做；直接读结构体字段的调用方
  会看到伪造结构里的内容（类型混淆面）。两项分别由 `kHideFakeProp` / `kHideFakeBuild` 门控。
- 初始化顺序（`hide_init.cpp::preload_init`）：`apply_hide_environment()` → map hider（仅当
  `MapsFilter|MapsMerge`）→ fake_prop（`kHideFakeProp`）→ `own_library_dir()` → phdr hider（仅当
  `ModuleDisguise`）→ memory hider（`kHideMemoryReplace`，否则直接 return）。
  每一步都打 `LOGI` 说明"做了什么 / 被策略跳过"，方便对日志二分。

### 4.5 `syscall/`（应用 SO 里的 `svc #0` 观察点）

**只做一件事**：把应用 SO 里的 `svc #0` 站点找出来装 Dobby instrumentation，让其它模块在 raw
syscall 层看到/改写进程行为。流程图见 `syscall/logic.md`。

分层（**只允许单向依赖**）：
`BinarySyscallFinder`（AArch64 机器码识别 svc + 回溯 x8 的 movz/movk/movn）
→ `syscall_scan`（机制：maps、可执行区间、扫描、`PatchGuard`）
→ `hooks/`（语义：mprotect 扫描、open 打印）
→ `syscall_hook`（策略：位图分派、加载监听、按消费者插桩）。

**关键事实与规则**
- **只插桩应用 SO**：`libc.so` 等被 `is_system_library_path()` 排除。应用调 `openat()/read()`
  走的是 libc 内部的 svc，**永远不会命中**；只有应用 so 自己内联的 `svc #0` 才会触发。
- **安装策略 = 只插桩「现在就有消费者」的号**（`0.8.4-W` 起，`syscall_hook.cpp:317`
  `hook_syscall_site`）：`instrument_all_sites_enabled()` 为假时，静态解不出的号
  （`syscall_number < 0`，`:327-329`）直接 `return true`，`!is_syscall_intercepted(nr)`
  （`:331-332`）也 `return true`。`on_syscall_instruction`(:350) 是唯一决策点 ——
  读 `x8` → `is_syscall_intercepted(nr)`（`:358` 快路径）→ 真才走 mprotect / `dispatch_svc_observers`。
  `register_svc_observer()`(:891)、`is_syscall_intercepted`(:882)。
  **为什么不是全量**：全量插桩会改写应用 so 里每一个 svc 站点的字节，Mod / 加固壳按
  AOB 特征扫描（`expected 1 match, found 0`）就会失败 → 后续 patch 落错位置 → 数秒后 SIGSEGV
  （`0.8.4-W` 实测定位，详见 §5.5-4.3）。全量插桩的 A/B 开关已随之删除，现为固定「按消费者插桩」。
- 就绪判据必须是 `is_library_linked()`（`syscall_scan.cpp:673`，一次 `dl_iterate_phdr`，返回即加载结束），
  不能用「maps 里出现执行段就 patch」：「等 linker 可见」这条假设已被真机推翻过一次，
  但**直接按 maps 可执行段 patch 更糟**（会把还在自解密/校验的库改坏）。
- 安装前四道校验（`instrument_with_checks`）：4 字节对齐 → 16 字节窗口（`kInstrumentPatchSize`）落在
  **同一** r-x 映射内 → `prepare_code_page_for_patch`(:862) 预演 mprotect 加写并恢复
  （MAP_SHARED 只读页会 EACCES，Dobby 的 memcpy 不检查返回值）→ `PatchGuard` 串行化
  `DobbyInstrument` → 前后 `read_self_memory`(:824) 对比 4 字节，静默失败则撤销登记。
- 读内存**一律** `read_self_memory`（raw `process_vm_readv`；不用 libc 版本，因为 crc hook 了它）。
- 扫描 fail-closed：`scan_memory_range`(:1019) 要求区间无空洞、可读、（默认）可执行，否则一个站点都不扫；
  内部按 64KB 分块读，`kScanLookBehind=64` 字节供跨块 x8 回溯。
- 排除目录由 `is_framework_owned_directory()`（`syscall_scan.cpp:119`）按**目录**判定：
  `/virtual/cache/`（插件 kirito / boxdebug 的解包目录）、`/virtual/system/`、`/files/.shim/`。
  按目录而不是文件名（插件名由用户自定，可能与访客 so 重名）。
  ⚠️ 曾为对抗某个检测器给 `/virtual/cache/` 开过例外，**已按要求整段撤销**：
  框架目录不扫描是既定行为。副作用：检测 so 若落在框架虚拟化目录里就不会被插桩。
- 观察者表 `kMaxSvcObservers = 16`（`syscall_hook.h:39`，注释「open 日志 3 + crc 7 + 余量」）；
  位图 `kSyscallMaskBits = 512`（`:40`）。表满时 `register_svc_observer` 返回 false 并 LOGW。
- 模块正常时**完全静默**：只保留 LOGE 与真正的异常 LOGW（Dobby 安装失败、区间不可读不可执行、
  visitor 未注册、worker 超时、request 无匹配 so 等）。排障要看流程日志时用
  `git show d89ec25:.../syscall_hook.cpp`（`0.7.95` 之前带诊断日志）。
- **代价**：被插桩的 svc 站点每次多一次 Dobby relay（保存/恢复整组寄存器）+ 一条位图查询。
  当前默认配置下消费者很少（open 日志已移除，只有 crc 这 8 个观察者），实际开销接近零；
  只有运行期调 `set_all_executive_mem_syscall_hook(true)` 打开之后才需要怀疑这里。
- `mprotect` 的 **libc inline hook 默认不装**（`hooks/mprotect.cpp`，`:153` 注释、
  `:158` 的 `force_inline=true` 安装点、`on_mprotect_syscall`）。要装必须
  运行期调 `box_vm_set_all_executive_mem_syscall_hook(true)`，由 `set_exec_mem_hook_installer` 回调补装。
  **不要改回无条件安装**：`DobbyHook(mprotect)` 在一次运行里能成功、下一次就以地址 0 调 mprotect
  崩在 `DobbyCodePatch+208`；而默认配置下这个 hook **没有任何消费者**（收益为 0）。
- `hooks/open.cpp`：**已移除**（`syscall/hooks/open.cpp` 现仅保留空壳 `install_open_log()`）。它曾经登记 `__NR_openat`/`__NR_openat2` 的 svc 观察者并打印 `open: openat at 0x...`。因它会为打印给应用 SO 的 openat 站点插桩（破坏完整性校验 / AOB 扫描），已整体移除。
  只在**调用前**打印，拿不到返回值，最终失败的打开也会打一行。
  不要改成 hook libc `open`：会影响 bionic 的命名空间解析，且与 io 的重定向打架。

### 4.6 `crc/`（对抗 libc/art 完整性校验）

> **当前状态：已注册（`preload.cpp` 的 `register_module("crc", &box::crc::preload_init, 400)` 已取消注释）。**
> 0.8.10（`6f692e0`）曾把它注释掉，所以那一版之后到本版之前的日志里**不该有** `crc:` 行；
> 现在起会看到 §4.6 末尾列的那几条关键日志。
> （`crc_svcbridge.cpp` 有 7 处 `register_svc_observer`（mprotect / openat2 / openat /
> newfstatat / fstat / statx / pkey_mprotect）、`crc_filehook.cpp` 另有 1 处 openat，合计 8 个 ——
> `syscall_hook.h` 注释里的「crc 7」是约数。）
> 想二分「是不是 crc 惹的祸」：历史上 `BOX_CRC_DISABLE=1` 即可（该 env 已在精简 env 时移除，因为 crc 本就没注册）；现在只能注释掉 `preload.cpp` 里 crc 的注册行来验证。

检测方套路：从 maps 找模块基址 → 读内存算 CRC →（或用 raw svc 读磁盘文件）→ 与磁盘逐字节比。

> **0.8.9 起改为「磁盘侧为主」**，不再是双向对等。原因（必须理解，否则会改回去）：
> 设某段可执行内存真实字节为 P（被 Dobby 打过补丁），磁盘上是 D。旧实现把
> `/proc/self/mem` 的读数换成 D、镜像文件填成 P，检测方分别走两条通道各读一次就得到
> D ≠ P——不需要任何额外信息就拿到了「内存与磁盘不一致」的结论，比不伪装还糟。
> 而内存侧**根本挡不住**：检测方可以直接解引用 `region.start` 算 CRC，没有 syscall 可拦。
> 所以内存事实只能承认是 P，
> 唯一自洽的策略是让**磁盘侧也输出 P**。
>
> | 情况 | 磁盘侧 | 内存侧 |
> |---|---|---|
> | 镜像容器就绪 | 读到 P | 不改写，就是 P |
> | 容器建不起来（memfd + 临时文件都失败） | 读到 D | 改写内存读数为 D |
>
> 判据是 `image_container_active()`（`crc_snapshot.h`），`sanitize_memory` 与
> `touches_image` 共用它。**新代码若要判定「要不要伪装内存」，必须走这个函数。**

**四条通道（按检出力从强到弱）**

1. **磁盘 → 内存**（`crc_snapshot` + `crc_filehook`）：为每个被索引模块生成「内容 = 当前活内存」的
   镜像文件，把对目标模块文件的只读打开重定向过去。先整份写磁盘文件（大小/ELF 头/程序头/节表不变），
   再用活内存覆盖**所有** `PT_LOAD`（可写段也覆盖，检测方从文件读 GOT 才有意义），按 `p_filesz` 截断。
2. **fd / 路径身份**（`crc_viewhook` + `io/view_filter`）：镜像 fd 的内核身份不是模块文件，
   一次 `fstat` 或 `readlink` 就能拆穿。四条修正——`fstat`/`fstatat(AT_EMPTY_PATH)`/`statx` 归还
   真实模块 stat、`readlink` 归还真实模块路径、`stat(镜像路径)` 同上、`getdents64` 藏掉
   `.artwork` 与 `.art_cache_*`。判定分两级：先比 `size == file_size + kImageSlackBytes`
   （一次整数比较，不发 syscall），命中才裸 `readlinkat` 确认。
3. **raw svc 层**（`crc_svcbridge`）：应用 so 的 svc 站点 + 匿名跳板页改写 + gate 里换路径/伪造身份。
4. **内存 → 磁盘**（`crc_image` + `crc_memread`，**仅兜底**）：只对容器建不起来的模块生效。

- **刻意不做**：不映射影子 libc、不改 `link_map`/`DT_DEBUG`/`r_debug`、不改 maps 视图、
  不伪造 libc.so 文件。只动「读到的字节」与「fd / 路径的身份」。原因见 `crc/README.md` 的对照表。

**关键约束（踩过的）**
- 默认目标模块 = **`libc.so,libart.so`**（`crc_image.cpp` `load_filter()`；历史上由 `BOX_CRC_MODULES` 覆盖，现已固定）。
- **不保留常开 fd**：检测方会枚举 `/proc/self/fd`，只要有一个「大小等于 libc 且以 ELF 头开头」的 fd
  就判成活内存镜像。磁盘字节每次 `open`→`pread64`→`close`；批量搬运用 `ImageReader`（一次 open、
  多次 pread、析构 close）。
- 镜像文件名 `<cache>/.artwork/.art_cache_<pid>_<idx>.bin`（子目录规避只扫一层的目录检测）；memfd 名
  `art-cache`。解析这个命名不要用 `sscanf`（热路径），见 `crc_snapshot.cpp:624-650`。
- **镜像重建必须节流**：`refresh_image_file()` 原来每次命中都整份重建（libart 几十 MB），
  检测方循环 open N 次 = N 次全量 pwrite，命中路径直接卡死。现为
  `kMinRefreshIntervalNs = 250ms`（`crc_snapshot.cpp:48`）+ `SnapshotSlot::last_refresh_ns`
  原子快路径（锁外读，取锁后再复查）；`ready`/`filled` 也是 `std::atomic<bool>`。
- `fill_image_locked()` 磁盘段优先 `copy_file_range`（`__NR_copy_file_range` 有 `#ifndef` 兜底），
  失败退回 pread+pwrite；PT_LOAD 写计划（`s_plans[kMaxImageRanges]`）建一次缓存。
- **匿名 svc 跳板桥**（`crc_svcbridge`）：检测方可能不经过应用 so 的 svc 站点，而是自己 mmap 一页写
  `orr x8,xzr,x6; svc #0; ret` 再 mprotect 成 r-x 调用。唯一可观察时机是那次 mprotect →
  确认页首 12 字节特征后改写成 `ldr x16,#8; br x16; <gate>`。gate 里换镜像路径 / 伪造 fd 身份。
  - `patch_stub_page` 改写完**必须** `mprotect(PROT_READ|PROT_EXEC)` 还回去（曾经留在 rw，
    检测方调用跳板必 SIGSEGV，等于暴露）。
  - gate 的 asm **保持 `bl` + 显式恢复 `sp`**，不要「优化」成尾调用 `b`：栈参数占 `[sp,#16)`，
    尾调用会让这块参数区留在栈上，相对 sp 寻址的调用者会读到错位数据。
  - 巡检线程 `stub_watchdog_main()`(:447)：`sweep_anonymous_stubs()`(:185) 枚举匿名小映射
    （非 `/` 开头、含 rx、≤256KB、每轮 ≤4096 页，一次 `read_self_memory` 读 16KB 窗口逐页匹配）+
    `instrument_probe_modules()`(:402) 自己扫应用 so。节奏：前 5s 50ms → 45s 200ms → 之后 1s，
    间隔按 `instrumented_library_count() > 0 ? 5 : 1` 自适应。
  - `collect_svc_site` **必须放行 `syscall_number == -1`**（检测方把号放 x8，静态解不出）。
  - `on_probe_svc_site`(:276) 的语义 = 框架的 `on_syscall_instruction`：`is_syscall_intercepted(nr)`
    快路径 → `__NR_mprotect` 先 `hooks::on_mprotect_syscall` → `dispatch_svc_observers`。
    **不要写成自定义 switch**：`DobbyInstrument` 对同一地址只成功一次，crc 抢在 syscall 模块之前装上时，
    框架的 open 日志 / exec-mem 扫描 / 其它观察者必须继续生效。
  - 站点安装**复用框架的四道校验**，不要只调 `DobbyInstrument`。
  - `remember_patched_site()` 对**失败也记**（框架已装时我们一直拿 `RS_FAILED`，不记就每轮白刷日志）；
    `kMaxPatchedSites = 256`：site 表从尾部往前扫（新站点总在尾部）。
- 已注册 7 个 svc 观察者：`mprotect`、`pkey_mprotect`、`openat`、`openat2`、`newfstatat`、`fstat`、`statx`。
  gate 还直连处理 `__NR_getdents64`（补读循环 + `io::filter_dirent_buffer`）。
- `crc_filehook` 的 `match_module()` 只对 `via_map_files` 走 `newfstatat`，普通路径靠 basename + 精确路径
  两级判定（这是有意的省 syscall 设计，别顺手改）。相对路径先读
  `readlink("/proc/self/fd/<dirfd>")`（去 ` (deleted)`）拼绝对路径；`AT_FDCWD` 的相对路径不处理。
- 镜像文件承载目录按可写性逐个尝试 `$TMPDIR/$TMP/$TEMP/$HOME/EXTERNAL_STORAGE`；preload 早期这些
  环境变量还没被 `ActivityThread` 设上时，从 `/proc/self/maps` 反推 `/data/data/<pkg>/{cache,files,code_cache}`。
- 总开关（历史上 `BOX_CRC_DISABLE=1` / `BOX_CRC_FILE_REDIRECT=0`，均已移除；crc 默认启用且磁盘侧重定向默认开，模块级注册行 `preload.cpp` 默认注释掉即整体停用）。

**0.8.9 新增的结构（改动前先读这几条）**
- **区间表是「三缓冲 + 每块独立读者计数」的不可变快照**（`crc_image.cpp` 的 `ImageTable` /
  `std::atomic<uint32_t> g_reader_count[kTableCount]` / `TableRead` / `publish_table`）。
  `prepare_images()` 与运行期 `add_image_module()` 都走「填草稿 → 挑一块非活动且计数为 0 的
  缓冲 → 写完切活动下标」。热路径用 `TableRead` 护栏（自增计数 → 复查活动下标**与
  `g_generation`** → 都没变才用；变了退回重来。只比下标有 ABA：写者连发三次发布会把下标
  转回同一块）。表在 `.bss`，不动态分配。
  ⚠️ 为什么必须是三块而不是两块：读者（`sanitize_memory`）持护栏期间要跑 `pread64`，几十 MB
  的模块可能持续几十毫秒。双缓冲下写者等不到读者就只能二选一——长时间阻塞在 hook 路径上，
  或带着未归零的计数覆盖（读者读到写了一半的表）。三块缓冲下写者总能挑到没人读的那块；
  实在都被占着就让本次发布**失败**（`crc: no free index buffer, ...`），索引保持原样，
  绝不让读者看到半张表。`publish_table()` 因此返回 `bool`。
  ⚠️ `image_module_at()` / `image_ranges()` 返回**内部指针**，只在当前调用栈内有效；要交给内核、
  要跨调用用、要进 `pthread` 都得先 `copy_image_module()` / `copy_image_module_path()` /
  `copy_image_ranges()`。长期缓存靠 `image_generation()`（每次发布 +1）判断失效。
- **`add_image_module()` 由 `crc_svcbridge` 在插桩应用 so 后调用**（`instrument_probe_modules` 里
  `g_scanned_libraries.push_back` 之后、`scan_exec_ranges` 之前）。理由：Dobby 改写了那个 so 的
  可执行段，检测方拿它的磁盘内容与活内存比 CRC 就能发现。注册完立刻
  `ensure_image_container()`，让磁盘侧从第一刻起就能输出活内存字节。
- **视图修正层**：`io/view_filter.{h,cpp}` 提供四个过滤器（`FdStatFilter` / `FdStatxFilter` /
  `PathViewFilter` / `DirentHideFilter`），`crc_viewhook.cpp:232-235` 是唯一注册者。
  `io/hooks_stat.cpp` 新增 `hooked_fstat`；`io/hooks_dir.cpp` 新增 `hooked_getdents64`。
  ⚠️ `hooked_getdents64` 的 `force_inline` 已被改回 `false`（`io_install.cpp:70`），
  即 libc `readdir` 内部的直接调用**不再**被拦 —— 目录遮蔽只在应用 so 经 GOT 调 `getdents64` 时生效。
  另：crc 已注册 → 这四个过滤器生效（历史上 `BOX_CRC_DISABLE=1` 时回到 nullptr，该 env 已移除）。
- **`filter_dirent_buffer` 返回 0 不等于 EOF**：某一批可能全被隐藏。两处调用点
  （`hooked_getdents64` 与 gate 的 `__NR_getdents64` 分支）都是**补读循环**，
  `io::kDirentFilterRetries`（8）轮用尽才当 EOF。直接返回 0 会让应用自己的目录少一截——
  这是副作用外泄，比不隐藏更容易被发现。读取文件名必须压在记录边界内（`d_reclen` 后的填充
  未必是 NUL），超长名字老实当「不隐藏」，不为此上堆。
- **`sanitize_memory` 读失败不再清零**（原来 `memset(out,0,...)`）。清零是自证：真实进程里
  这段内存不可能整片是 0。保留原字节最坏只是这次没伪装成功。
- **加载时同步插桩（本版新增，`on_library_loaded`）**：这是整套机制的关键一环，改之前必须先读懂。
  检测方的套路是：在自己的 constructor / JNI_OnLoad 里 mmap 一页匿名内存、
  写入 `orr x8,xzr,x6; svc #0; ret`、mprotect 成 r-x，然后**几十毫秒内**就通过函数指针发
  `openat2` 读 libc.so。它建跳板到首次调用之间只隔几十条指令，crc 原来的两条异步路径都抓不到：
  ① `stub_watchdog_main` 轮询 maps（改前最早 50ms 一轮）；② 框架的 `scan_after_load`（要等
  syscall 模块的加载监听命中同一个 so）。
  注意 Android 的 linker 是在 dlopen **内部**跑 DT_INIT / DT_INIT_ARRAY 的，所以这个
  返回点是在 so 的 constructor **之后**；它真正挡住的是「调用方拿到句柄之后的第一件事」，
  对 JNI 库就是 JNI 注册 + 那次 Java → native 调用（毫秒到秒级），比轮询确定得多。
  **修法**：`syscall_hook.{h,cpp}` 新增 `register_library_load_observer(LibraryLoadObserver)`
  （表容量 `kMaxLibraryLoadObservers = 4`，与 svc 观察者同样的「先写表项再 release 递增计数」发布方式），
  在 `on_load_return` 里于 `scan_after_load` **之前**同步分发 —— 那一刻 linker 已完整发布该 so、
  而调用方才刚拿到句柄、还没用它。crc 侧注册 `on_library_loaded`：判
  `is_app_so_path` → `instrument_library(path)`（先 `add_image_module` 进镜像、再 `scan_exec_ranges`
  装 mprotect/openat/openat2/newfstatat/fstat/statx 站点）→ 顺手 `sweep_anonymous_stubs()`。
  于是检测方那次建跳板的 `mprotect` 会在执行前同步被拦下改写，完全不靠调度。
  `install_svc_bridge()` 末尾还会先对**已加载**的库同步跑一次 `instrument_probe_modules()`。
  并发：`g_scanned_libraries` / `g_sites_instrumented` / `g_patched_sites` 现在会被巡检线程与
  dlopen 返回点线程同时访问，统一由 `std::recursive_mutex g_instrument_mutex` 串起来
  （递归是因为 `collect_svc_site` 里可能再进 `instrument_library`）。
  ⚠️ 别把这条同步通知挪到后台线程去「减轻主线程负担」：它挡着的正是检测方启动流程，
  挪走就回到原来那个抓不到的窗口。
- **容器就绪时不再装 `crc_memread` 那套 libc inline hook**：`install_memory_hooks()` 先调
  `every_module_has_container()`（内部会补一次 `ensure_image_container`），全就绪就直接返回。
  理由：`sanitize_memory` 对 `image_container_active()` 的模块一律跳过，那套 hook 对结果零影响，
  却会在 libc **可执行段**留下 read/pread/preadv/readv 的入口补丁 —— 正是检测方逐段 CRC 抓到的
  东西（实测 13 项里 0xd5000 那段就是它）。容器没建起来的模块仍需要它兜底，所以判据是「全部就绪」
  而不是无条件跳过。`crc_init.cpp` 的顺序因此改为：`prepare_images()` → `prepare_image_files()`
  → `install_memory_hooks()` → `install_file_hooks()`（容器必须在判据之前就绪）。

### 4.7 `link/`（native↔native 的注册与互调通道）

访客进程 ↔ service（`:black`）之间的一条**双向 native 调用通道**。只有一条传输层（socket）+ 一个可选的数据面（共享内存），
**没有 binder**，因为它无法全覆盖（见下）。

| 平面 | 实现 | 说明 |
|---|---|---|
| 控制面 | AF_UNIX `SOCK_SEQPACKET` **抽象命名空间**，地址 `\0blackbox.link.<uid>` | 地址只由 `getuid()` 推导，**不需要任何环境变量**；`SOCK_CLOEXEC`，exec 出去的子孙不会继承 |
| 数据面 | 每端一块共享内存环 + `SCM_RIGHTS` 传 fd（`link_shm.cpp`） | 载荷超过 `kInlineLimit=1024` 才走它；建不起来只是退回内联，不失败 |

- **为什么不能有 binder**：native 侧要当服务端，第一个 `AIBinder*` 只能来自 `AIBinder_fromJavaBinder`（要 ART）或 servicemanager 注册（要 `servicemanager:service_manager add` 权限，应用域没有）；binder 句柄不能经 `SCM_RIGHTS` 传递；fork 继承的 `/dev/binder` 因 `binder_proc` 是 per-open 的也不可复用。而 `vmpreload` 会被加载进 vapp 的**所有**子进程，绝大多数没有 ART（`ProcessBuilder` 起的 `ls -la /` 就是）→ 只有 socket 能做到全覆盖。这也是「配置不再沿 exec 链用环境变量传递」的落点。
- **身份与配置由宿主解析**：服务端用 `SO_PEERCRED` 拿到内核可信的 pid，回问 Java 侧注册的 `VpidResolver`（`LinkEncapsulation.resolveByVpid`）/ `ChildResolver`（`LinkEncapsulation.resolveChild`）/ `ClientResolver`（`LinkEncapsulation.resolveClient(pid)` → `BProcessManager.findProcessByPid`），拿不到再沿 `/proc/<pid>/stat` 的 ppid 链找已注册的虚拟进程祖先（`link_ancestry`）；`RemoteConfig` 由 `ConfigResolver`（`LinkEncapsulation.resolveConfig` → `BEnvironmentX` + `ProcessCore`）当场算。客户端**不需要**任何 Java 侧代码，也不需要环境变量。
- 事务码（`link_protocol.h`，`enum SockCode : uint32_t`）：`kSockRegister=1`（客户端注册，回包顺带带 `RemoteConfig` 与隐藏名单）/ `kSockInvoke=4`（双向调对方函数）/ `kSockQuit=5`（服务端下发的自杀）/ `kSockSetHiddenLibraries=6` / `kSockSetClientConfig=7` / `kSockAttachRegion=8`（`SCM_RIGHTS` 传共享内存 fd）；`kSockReply=0` 是回复专用码。方向由发起方决定，不是「客户端码 / 服务端码」。注册即隐含「keep alive」——**没有 unregister / pull-config 这类码**：连接断了就等于注销，配置总在注册回包里给全。
- `link_registry`：`register_handler(functionId, Handler)` / `dispatch_handler` 是「互相调用对方 native 函数」的函数表，`Handler = bool(*)(const uint8_t*, size_t, std::vector<uint8_t>*)`。**dispatch 时不持锁调 handler**（handler 内部再注册会自锁）。载荷超过 `kMaxPayload=64KB` 时回 `kErrTooLarge` 并回空数组，**不截断**。
- **框架名单（`box::config`）**：`config/framework_config.{h,cpp}` 持有四份表 —— `hidden`（短名）/ `self`（so 全名）/ `shim`（so 全名）/ `directories`（目录子串）。**权威来源是 Java 侧 `LinkEncapsulation`**，注册回包（`kProtocolVersion=4`：`i32 hasSets` + `LibrarySets`）与 `kSockSetLibrarySets` 下发，native 侧只保留一份「service 还没连上」的编译期兜底表 `kBootstrap*`。查询接口 `is_self_library` / `is_hidden_library` / `is_owned_directory` / `is_shim_library` + 四个 `*_count()`/`*_at()` 遍历，**全部无锁、无分配**（定长快照 + 一次 acquire 读；旧快照永不释放，vfork 子进程可能还在读）。发布 `publish(LibrarySets)` 是「整份填好再换指针」，`has_*` 标志区分「这一桶不动」与「显式清空」；`set_publish_listener` 给 PLT 后端补 `bytehook_add_ignore`。改了名单却漏了标志 → 一次「只下发隐藏名单」会把 self/shim 表清空，PLT 腿立刻给自己打补丁。
- `link_hidden`：把下发内容发布进 `box::config`，再接管 `hide/map_hider.h` 的 `set_maps_line_filter` + `hide/phdr_hider.h` 的 `set_extra_disguise_matcher`（`needs_disguise()` 末尾追加判定）。名单在 socket **注册回包里就地带回并立刻应用**，不等后续推送。
- `link_shm`：每端一块 256KB 的环形区（`kRegionCapacity=256*1024`，头 4KB，记录 = `u32 length` + 数据，可跨环尾两段拷）。同步用 `__atomic_*` 的 acquire/release，**不用 `PTHREAD_PROCESS_SHARED` 互斥量**（单生产者单消费者不需要锁，bionic robust mutex 跨进程在低版本有坑）。fd 用 `syscall(__NR_memfd_create=279, MFD_CLOEXEC)`（`memfd_create` 的 libc 包装是 API 30 才有，minSdk 23 只能走 syscall），失败退回 `/dev/ashmem`。
- 构建（按工作范围分目录，**service 侧不放在 box-native**）：`libvmpreload.so` 编 `Bcore/box-native/src/main/jni/link/` 下的 `link_registry/link_hidden/link_client/link_socket/link_shm`（`BOX_LINK_SOURCES`，`preload.cpp` 里 `register_module("link", &box::link::preload_init, 0)` —— link 是必须组件，排最前并阻塞等 clientconfig）；`Bcore/src/main/jni/link/` 下的 `link_service.*`（注册表/下发/反向调用）与 `link_ancestry.*`（祖先链归属，唯一调用方是 `link_service.cpp` 的 `resolve_client`）**只**编进宿主 `libbmlink.so`（`Bcore/src/main/jni/`，`Bcore/build.gradle` 新增了 `externalNativeBuild`），该库再从 box-native 取两端共用的 `link_registry/link_socket/link_shm`。`bmlink` 的 `target_include_directories` 挂三个根：本模块 `jni/`（`link/link_service.h`）、`box-native/.../jni/link/`（共用头裸名互引）、`box-native/.../jni/`（`log.h`）。`bmlink` 与 `vmpreload` 编了同一份 `link_registry`，**`bmlink` 加 `-Wl,-Bsymbolic`** 防止同进程时符号串味。
- ⚠️ **绝不能在 socket 连接的读线程里对同一条连接发同步请求**（例如 `kSockRegister` 里调 `push_*_to`）：回包没人读，必然等满 800ms 超时。配置/隐藏名单必须随注册回包一起返回。同理，**客户端的读线程必须在发注册请求之前启动**（`start_reader` 要排在 `client_register` 前面），否则注册回包同样没人读 —— 症状就是 `link-sock: request 1 to pid X timed out` 每 800ms 刷一次、无限重连。
- ⚠️ **取锁顺序固定 `mutex → region_mutex`**，且任何会回调 Java 的函数（`config_for` / `resolve_client`）都必须在**锁外**调用 —— 它内部会再取同一把 `mutex`，也会进 `BProcessManager` 自己的锁，持锁调用必自锁。`service_set_remote_config` 因而拆成「锁内抓快照 → 锁外算配置 → 锁内写回 → 锁外推送」四步。
- ⚠️ **`Connection` 用引用计数（`refs`）而不是 `unique_ptr`**：读线程停在 `poll(conn->fd)` 上时，另一线程删掉对象就是 UAF。`find_connection` 返回值**已 retain**，用完必须 `release_connection`。关闭走 `close_connection`（会回调 `peer_gone`），不要直接 `close(fd)`。
- ⚠️ **fork 出来的子进程必须重建全部客户端状态**：fork 只复制调用线程，link 的 socket 连接线程在子进程里不存在，可 `ClientState::thread_started` 却被原样继承 —— 子进程再调 `client_start()` 会直接 `return true` 永不建线程（症状：`ps` 里明明有该 pid，注册表里就是没有）。解法两层：① `pthread_atfork(nullptr, nullptr, on_fork_child)` 在 child handler 里换一份新 `ClientState`（拷 `seed`/`dispatch`/`on_registered`/`running`，`seed.pid = getpid()`，继承来的 fd 直接 `close()`，`forked = true` 让连接线程先 `usleep(150ms)` 等 fork+exec 走完）；② `client_state()` / `state()` 每次按 `getpid()` 惰性校验，pid 变了就重建（子进程可能再也不碰 link 的接口，atfork 之外还要有兜底）。**两条都绝不能 lock 旧状态的互斥锁** —— 旧锁可能正被已经消失的线程持有，一 lock 就永久卡死。
- ⚠️ **`hooked_execve` 的 `inject_guest` 必须把「本进程是虚拟进程」也算进去**：vapp 由 zygote fork 出来，环境里没有 `LD_PRELOAD`（`libvmpreload.so` 靠 `System.loadLibrary` 的 `DT_NEEDED` 进入），它 `exec` 的 `sh`/`logcat` 等路径都在 `/system/bin` 下，只按路径判断会一律漏注入。正确的判定是 `program_is_guest || interpreter_is_guest || (redirect_snapshot() != nullptr && internal_prefix[0] != '\0')` —— 虚拟进程的子孙一律视为同一条链上的进程。
- Java 入口：service 侧 `xin.micro.blackbox.server.LinkNative`（`System.loadLibrary("bmlink")`，native 方法全 `n` 前缀；两个 `@Keep` 静态回调 `resolveClient(int)` / `resolveConfig(int,int,String)` 供 JNI 反调）+ `LinkManager` + `BLinkManagerService`（AIDL `ILinkManager`，注册名 `ServicesNames.LINK_MANAGER = "link_manager"`，`BindProvider` 的 `VM` 方法可取到）。app 侧 `LinkProcessActivity`（主菜单「已注册进程」）通过 `LinkRepository` 查看/远程自杀。**访客侧没有任何 Java 代码**。
- 完整文档见 `docs/link.md`（架构图、协议表、身份解析三级、SPSC 环布局、生命周期、排查表、已知限制）。改 link 之前先读它。

### 4.8 环境变量

**全仓 `getenv` 只剩两处**：`preload.cpp` 的 `is_enabled()` 与 `link/link_client.cpp` 的
`resolve_vpid()`，读的都是同一个 `box::kVpidEnvName`（`vm_vpid.h` 的 `BOX_VPID`）。
`crc/crc_snapshot.cpp` 里那几个 `TMPDIR` / `HOME` 是标准临时目录探测，与框架配置无关。

| 变量 | 作用 | 默认 |
|---|---|---|
| `BOX_VPID` | **唯一的引导变量**：exec 时下发的是**父进程**的 vpid，既是 preload 总开关又是 link 注册的 `isChild` 键 —— service 收到后分配一个属于子进程自己的 vpid 并回下 clientconfig | 未设 = 非虚拟进程 |

**已彻底删除、源码里连过滤逻辑都不再有的历史变量**（不要再加回来，任何新配置都应当走
clientconfig）：`BOX_VM_PRELOAD` / `BOX_VM_ALL_EXEC_MEM_SYSCALL_HOOK` /
`BOX_VM_SYSCALL_INSTRUMENT_ALL` / `BOX_VM_SYSCALL_SKIP_UNKNOWN_SITES` /
`BOX_VM_SYSCALL_DUMP` / `BOX_VM_LOG_OPEN` / `BOX_IO_INTERNAL_PREFIX` /
`BOX_IO_EXTERNAL_PREFIX` / `BOX_IO_USER_ID` / `BOX_IO_HOST_PACKAGE` / `BOX_IO_PATH_TRACE` /
`BOX_IO_HOOKS_OFF` / `BOX_IO_GUEST` / `BOX_HIDE_PROFILE` / `BOX_HIDE_FEATURES` /
`BOX_HIDE_OFF` / `BOX_HIDE_ON` / `BOX_LINK_HIDDEN` / `BOX_LINK_IDENTITY` / `BOX_CRC_*` /
`BOX_HOOK_DEBUG`。

注意 `BOX_*_SOURCES`（CMake 变量）与 `BOX_*_H`（include guard）不是环境变量。

## 5. 已知风险 / TODO

### 5.1 legacy binder 代理（已全部迁移）
`ActivityTaskManagerStub` 曾继承 `BinderInvocationStub`（`queryLocalInterface()` 返回 reflect.Proxy，
被 native 调用会触发 §3.3 的 CheckJNI abort），**已改为 `ClassInvocationStub` + `InvocationBridgeBinder`**，
对外只暴露 dex 定义的真实 `IActivityTaskManager$Stub$Proxy`。
`BinderInvocationStubX.parseParamsFromParcel` 的接口描述符错位**已修**：现在先把指针拨回 0，
再依次尝试「3 个 int32 头 + String16」与「纯 String16」两种编码，并以
`dataPosition()==dataSize()` 校验；都不匹配则放弃 hook 退回纯转发。

> `BinderInvocationStub`（返回 reflect.Proxy 的那套）仍被约 60 个次要服务继承，那些服务不会被
> native 直接调用，暂不逐个迁移。

### 5.2 独立原生崩溃（与框架 hook 无直接关系，需符号）
- `cn.kuwo.player:service` 的 `libp2p.so` SIGABRT（TP2P native），无 Java 帧。
- `com.eltavine.duckdetector`（DuckDetector，检测虚拟化/root）的 `libduckdetector.so` SIGILL
  （`ILL_ILLOPC`，`x17 == pc`，base+0x9e870），栈顶是它自己的 TEE 完整性校验路径。
  最可能是 syscall 模块改写它的 svc 指令被完整性哈希发现。
  ⚠️ **二分前先注意 crc 模块早就是关的**（`preload.cpp:78` 注释），所以只剩一个嫌疑：
  `register_module("syscall", ...)` 那一行。二分手法：注掉它，再注掉 `hide`。

### 5.2.1 `InstallResult` 的 `duplicate` / `conflict` 是**从未实现的字段**（新发现）
`hook/hook_backend.h:105` 的注释声称「同一 (symbol, callee) 的重复安装由 `install()` 的
`g_install_records` 去重：同一替换实现再装 → 复用结果并置 `duplicate`，不同替换实现 → 拒绝并置
`conflict`」，`InstallResult`（`:140`）也确有这两个字段。但 **`g_install_records` 在全仓库只有这一行注释**，
没有任何 .cpp 定义它；`duplicate` / `conflict` **从未被写为 true**。

后果：重复安装同一个 (symbol, callee) 不会去重，会静默创建第二个 ByteHook 任务
（不改 GOT，只在回调报 `GOT_VERIFY` 失败）——正是注释里警告的那个现象。
当前没有业务代码依赖它（io 表里没有重复项），所以不是活跃 bug，但**不要以为去重已经生效**：
要加依赖时得先真的实现 `g_install_records`，或自己保证表里不重复。

### 5.3 libanort.so 的 LRT permission fault（未闭环）
guest `com.ChillyRoom.DungeonShooter` 启动约 0.3s 后 SIGSEGV：`esr 0x9200004f`（页已映射但不可写）、
`fault addr 0x7623xxxxxx`（**匿名 mmap 区**，不是 malloc 区），栈为
`art::jni::SmallLrtAllocator::Allocate + LocalReferenceTable::Initialize + Thread::Init +
Runtime::AttachCurrentThread` ← `libanort.so` 自建线程 Attach JNI。调用者落在**匿名可执行映射**
（自解密/加壳迹象）。

已排除的假设：①「等 `is_library_linked` 再 patch 就安全」—— 真机回归崩得一模一样（时序 216ms→210ms）；
②插件目录误扫描（已由 `is_framework_owned_directory` 修掉刷屏）。
已确认的确定性缺陷（都已修）：Dobby 并发补丁未串行化、maps 走 stdio 踩 hide 的 fd 记账表。
剩余嫌疑：`libc mprotect` 被 Dobby inline hook（默认已关闭）；-1 站点的补丁。
排查手段：取 tombstone 的 `/proc/self/maps`，
与 `libanort.so` 的 ELF 段表对照，确认 `0x7623xxxxxx` 那段匿名 r-xp 是不是它的自解密区。
**根治需要 stop-the-world 或 seccomp 级协调**，不在当前范围。

### 5.4 栈预算：hook 里的栈按几百 KB 算，不按 8MB
访客**任意线程**都可能进 hook：Kotlin 协程 worker（默认线程栈 1MB 级以下）、Binder 线程、
`Runtime.exec` 的 **vfork 子进程直接复用调用线程栈**。

- 教训：`hooks_exec.cpp` 曾在函数里声明 ≈90KB 定长数组，在 `DefaultDispatcher-worker` 上撞 guard page
  崩 `SEGV_ACCERR`（`x29-sp = 0x15a30 = 88,624 B`，故障地址 `sp+0x120`）。
- 新写 hook 时：大缓冲放 `.bss`（配原子单飞标志；**注意 vfork 子进程与父进程共享地址空间，
  不能用会把父线程一起卡死的锁**），或用 `char (&x)[N] = g_scratch.x;` 引用数组别名保持 `sizeof`。
- 当前残留：**已清零**。`normalize_path_in_place`（`io_util.h`）改成真正的原地算法，
  不再开 `char normalized[PATH_MAX]`；`apply_redirect_into`（`redirect.cpp`）的映射结果直接写进
  调用方的 `out`，不再多开一份 `char mapped[PATH_MAX]`。两者合计省掉约 8KB/hook 调用。
- **`0.8.4-W` 又把 io/syscall 里剩余的大栈缓冲全部改成 `thread_local`**（不是 `.bss` + 单飞）：
  `io/redirect.cpp`（`resolved`/`mapped`）、`io/path_util.cpp`（`ResolveScratch{base,real}`、
  `resolve_at_path` 的 `buffer`、`fallback_realpath` 的 `absolute`）、`io/hooks_cwd.cpp`
  （`reversed`/`mapped`）、`io/hooks_link.cpp`（`target`/`reversed`）、`io/hooks_perm.cpp`（`reversed`）、
  `io/hooks_temp.cpp`（`TemplateScratch`）、`io/hooks_exec.cpp`（`trace_path`/`line`）、
  `syscall/syscall_hook.cpp`（`record_pending_load` 的 `caller_path`）、`syscall/syscall_scan.cpp`
  （`is_app_so_path`/`is_worth_scanning` 的 `normalized`）。
  选 `thread_local` 而不是 `.bss` 三个理由：①这些函数都不重入（`exec_env.cpp` 的
  `map_path_list_into`/`map_preload_list_into` 除外，它们在 `hooked_execve` 的单飞区内）；②vfork 子进程与调用线程共享 TLS，但父进程此时被挂起，
  不存在并发写；③不需要引入新的锁（锁在 vfork 里会把父进程一起卡死）。
  **注意** `io/hooks_temp.cpp` 是唯一需要运行时防重入的：`TemplateScratch::in_use` 为真时直接放弃映射
  透传原模板（语义损失 = 那次临时文件不虚拟化，不会崩）。

### 5.5 其它待回归 / 待办
1. **release 首次真正走 R8**（`0.8.00`）：需验证宿主启动、插件加载（boxplugin.json mainClass）、
   StubActivity/Service/ContentProvider 跳转、mirror 层取隐藏 API、app 自定义 View 在 layout 里 inflate。
2. `io` hook 表从 79 扩到 **100** 条后未经真机回归；重点看 `mount/chroot/quota`、mktemp 家族、
   `scandir` 自实现、`statvfs` 字段转换。
3. `crc` 与检测方是持续对抗：最近一次实测报了 13 项「可执行段被改写」。
   注意检测方的段级比对是 `crc32Of(region.start)` **直接解引用自身地址空间**，不经任何 syscall ——
   内存侧 hook 天生无效，唯一出路是让**磁盘侧**读到与活内存一致的字节（镜像 / 跳板改写）。
   **0.8.10 已按这个结论重构**（见 §4.6 开头）：内存侧不再改写、磁盘侧为主，并把 fd / 路径身份
   （`fstat` / `readlink` / `getdents64`）补齐。
   **已定位的最后一个缺口（本版修复）**：检测方那 13 项里没有一项「libc 磁盘读取身份不一致」，
   说明 gate 从未拦到它那次 `openat2` —— 它读到的是**真实的** `libc.so`，于是活内存里所有
   inline 补丁全部暴露。原因是时序：检测方在自己的 constructor 里建匿名跳板、几十毫秒内就发
   raw svc，而 crc 只有「后台线程轮询 maps」这条异步路径，抓不到那个窗口。修法见 §4.6 末尾
   「加载时同步插桩」。启用后要按下面的日志逐条验：
   `crc: %zu image container(s) ready`（0 说明磁盘侧根本没法伪装，后面全白搭）；
   `crc: file redirect installed (... raw svc=on ...)` 与
   `crc: self-test ... kernel=<镜像> view=<真实模块路径> fstat_size=<真实大小>`
   （后两项没还原成真实值就说明视图层没接上）；
   `crc: instrumented N syscall site(s) in <so> at load time`（N=0 说明检测方 so 里没扫到
   可插桩的 svc 站点，此时只剩巡检兜底）；
   `crc: anonymous syscall stub at %p redirected to gate`（检测方建跳板时被同步改写）。
4. `mprotect` hook 若将来要默认打开，先解决 `DobbyHook(mprotect)` 的地址 0 不确定性。
4.1 **Dobby 会把目标页强制改成 r-x 且不还原**（`code-patch-tool-posix.cc::DobbyCodePatch`
   里两次 mprotect 的返回值都不检查、`return kMemoryOperationSuccess` 恒定成功）。原本 rwx 的页
   （JIT / 自解压 stub / Mod 的 direct-patch 代码）被降权后自写即 SIGSEGV。已在
   `syscall_scan.cpp:capture_code_pages`/`restore_code_pages` 里按页记录并补回原权限
   （`capture_code_pages` 在 `:939`、`restore_code_pages_strict` 在 `:989`），
   `syscall_hook.cpp` 与 `crc_svcbridge.cpp` 的插桩点都在 `DobbyInstrument` 之后立刻调用
   （**失败路径也要恢复**，DobbyInstrument 在查重前就已经降过权）。
   **0.8.9 追加**：ShadowHook 的 arm64 补丁更激进 —— 把函数入口页 mprotect 成 rwxp 且**从不还原**。
   因此新增 `restore_code_pages_strict()`（`cd8d66a` 引入）：与 `restore_code_pages` 的区别是
   后者只补「原本含 PROT_WRITE 的页」，前者**无条件**对每页 mprotect 回 capture 记录的权限。
   `hook_backend.cpp` 的 `install_inline()` 对 kShadowhook 腿补丁前 `capture_code_pages(target, 16, pages, 2)`、
   补丁后无论成败都 `restore_code_pages_strict()`。
   ShadowHook 的 island（二级跳转）走 `mmap(PROT_READ|WRITE|EXEC, MAP_ANON)`，本身是匿名 rwxp，
   这是独立问题、不在修复范围。
4.2 `is_short_function_head` 只能用于**函数入口**。svc 站点与调用返回点都在函数内部，
   必须用 `has_terminator_in_head`（只认 ret/br/b）：svc 后面紧跟 `cmn x0,#-4095; b.hi; ret`
   是 bionic 的常态，用严格判据会把绝大多数合法站点误判成短函数而全部跳过
   （`0.7.96` 引入后启动日志里连续刷 ~200 行 skip 就是这个原因）。
4.3 **`d89ec25..1783807` 区间闪退已定位到根因：svc 全量插桩改写了应用 SO 的代码字节**。
   访客 `com.ChillyRoom.DungeonShooter`（Unity IL2CPP + Mod 的 `libYourSaviour.so` direct-patch）
   崩在 `Main.StartRoot` 之后。决定性证据来自 Mod 自己的日志：
   `E Mod_Menu: ProcessPurchase signature-call AOB expected 1 match, found 0` ——
   Mod 在 `libil2cpp.so` 里按**字节特征（AOB）**扫描，期望命中 1 次实际 0 次，说明代码字节
   已被改写。改写者是 `syscall_hook.cpp:hook_syscall_site` 的**全量插桩**：旧策略给应用 SO 里
   **每一个** `svc #0` 都装 `DobbyInstrument`（含静态解不出号的 -1 站点），而 Dobby 会在站点处
   写入跳板分支。于是 Mod 的特征扫描失败 → 后续 patch 落在错位置 → 数秒后 SIGSEGV
   （第二轮回归日志里形态已从 SIGBUS 变成 `status=11(SIGSEGV)`，崩溃点从 ~300ms 后移到 ~5.8s）。
   **已修**：改为“按消费者选择”——`hook_syscall_site` 只给 `g_intercepted_syscalls` 位图里有的号
   装站点，-1 站点默认跳过；`install_hooks()` 不再无条件登记 `__NR_mprotect`，改为跟
   `is_all_executive_mem_syscall_hook_enabled()` 走（`set_all_executive_mem_syscall_hook(true)` 时补登记）；
   `open.cpp:kDefaultLogLimit` 从 200 改为 **0**（默认不登记 openat 观察者，否则 openat 站点仍会被
   大面积插桩）；无消费者时四处整条链路短路：`preload_init`、`scan_after_load`、
   `on_dlopen_enter`、`on_android_dlopen_ext_enter`（最后两个尤其重要 —— dlopen 的**返回点**
   本身就落在应用 SO 的调用方里，照样会改写字节）。
   历史上曾用 A/B 开关恢复全量插桩行为（已移除；现为固定「按消费者插桩」）。
   仍需注意：`hide/map_hider.cpp` 的锁序反转会让 ART 的 uffd 操作超时
   （日志 `userfaultfd: MOVE ioctl seems unsupported: Connection timed out`），之后 uffd 托管页
   被访问即 SIGBUS —— 这是**独立的第二诱因**，当前实现已做无锁分类 + 锁外 read，但任何新增的
   “持锁 + 阻塞 syscall” 都会让它复发。
5. ~~`ContentProviderDelegate.injectHook()` 仍是注释状态（`:65`），确认是否要恢复。~~
   **已结案**：确认不恢复。那段注释代码已被 `ContentProviderStub` / `SettingsProviderStub` 的
   `wrapper()` 方案取代，注释块连同 `mProvider` 字段一起删除；`init()` 里同样的
   `instanceof Proxy` 判断也一并放开，避免重复包代理。
6. ~~仓库根目录的 `libduckdetector.so`（1.7MB）被 git 跟踪~~。**已处理**：`git rm --cached`
   （文件仍在工作区，只是不再入库），`.gitignore` 补了对应规则。
7. ~~`preload.cpp` 的注释仍在讲已删除的 `quit` / `fatal` 模块~~。**已修**：注释改写为
   说明这两个模块及其"绕过门控"的特例都已移除。
8. 根目录空文件 `TODO`（0 字节，内容在 `0.7.80` 已清空）已删除；真实待办统一记在本文件 §5。
9. `Bcore/module.md` 里 `<-main<-share //待实现` 指向一个从未存在的 `:main` 模块，已改写为实际分层。
10. **插件目录重构（0.8.12-W）**：`examplePlugin/` → `plugins/plugin-kirito/`、
   `boxdebug/` → `plugins/plugin-boxdebug/`，并以 kirito 为蓝本重置出 `plugins/plugin-example/`
   模板；三个模块的 `build.gradle` 收拢到 `gradle/plugin-common.gradle`（按有无
   `src/main/cpp/CMakeLists.txt` 自动切 native 构建）；`settings.gradle` 用 `projectDir` 重定向
   保持平铺模块名。同一批还改了 `PluginManager.java:77` 的示例名（`examplePlugin.zip` → `kirito.zip`）、
   `DexKitCompat.java` / `box-native/build.gradle` / `Bcore/module.md` / `doc/plugin_ai.md` 里的旧路径说法。
   **`plugin-boxdebug` 的 java 包名 `com.boxdebug` 故意没改** ——
   `core/HookRecord.java:102` 用 `frameClass.startsWith("com.boxdebug.")` 过滤自身栈帧，
   改包名会静默让浮窗把自己的调用也记进日志。详见 §1 / §2.1 / §3.6。
11. **「所有文件访问」(`MANAGE_EXTERNAL_STORAGE`) 是对访客一律伪造为已授予的**（`AllFilesAccess`）。
    访客与宿主同 uid、包名却是访客自己的，系统按访客包名查 appops/权限必然回未授予，
    MT 管理器这类 App 会因此禁用整个文件管理功能。落点（全部只在 `isVirtualProcess()` 内生效）：
    `Environment.isExternalStorageManager(File)` 先问 appops（`OP_MANAGE_EXTERNAL_STORAGE` = **92**，
    R 之前是别的 op，所以全部逻辑过 `BuildCompat.isR()`），`MODE_DEFAULT` 才退到
    `Context.checkPermission` → `IActivityManager.checkPermissionForDevice`。
    因此三处同时放行：`AppOpsManagerStub`/`SmtOpsManagerStub`（`AllFilesAccessAppOpHook`）、
    `ActivityManagerStub` + `PermissionManagerStub` + `LitePackageManagerStub`
    （`AllFilesAccessPermissionHook`），外加 `PackageManagerCompat.generatePackageInfo` 把
    `requestedPermissionsFlags` 的 `REQUESTED_PERMISSION_GRANTED` 位标上。
    **返回值形态是这条链上最容易踩的坑**：`checkOperation*` 恒返回 int，但
    `noteOperation*`/`startOperation*`/`noteProxyOperation*` 的返回类型在版本间变过
    （早期是 int，较新版本是 `SyncNotedAppOp`，框架会立刻读 `getOpMode()`），写死任何一种都会在另一端
    `ClassCastException`。`ActivityThread.sPermissionManager`（Android 11+，私有静态字段）必须主动
    换掉，否则 `getPermissionManager()` 的静态缓存会让 hook 失效；该字段已补进
    `mirror.android.app.ActivityThread`，老 ROM 上 `RefClass` 解析失败时保持 null。
    `PermissionCacheCompat` 里额外关掉 `disablePackageNamePermissionCache` 与 `disableAppOpModeCache`
    （两个独立缓存，只关 `sPermissionCache` 不够；后者 Android 16 才有，低版本静默失败可接受）。
12. **Dobby arm64 重定位只认「LDR 字面量」的两种编码，撞上 LDRSW/PRFM/SIMD 变体直接 `assert(0)` 杀进程**
    （访客 `com.netease.mc.m4399` 的 `:blackboxa64:p0` 实测 SIGABRT，abort message 就是
    `InstructionRelocationARM64.cc:208 ... assertion "0" failed`）。根因：`inst_is_ldr_literal` 的判据
    `(instr & 0x3B000000) == 0x18000000` **不含** bit26(V) 与 bit30:31(opc)，于是 7 种字面量编码全进同一个
    分支，而分支里只处理 `opc==0b00`(LDR Wt) 与 `opc==0b01`(LDR Xt)，其余落到 `UNIMPLEMENTED()`
    （`external/logging/logging/logging.h:87` = `FATAL` + `assert(0)`）。**插桩是「能装就装、装不了就跳过」
    的尽力而为操作，一条不认识的指令 abort 掉宿主应用不可接受**，已按这个原则改成返回错误码。
    落点（本地 vendored Dobby，改 vendored 代码是本项目既定做法，见 §8 三次历史补丁）：
    `Bcore/box-native/Dobby-latest/source/core/arch/arm64/registers-arm64.h` 补 `CPURegister::S(int)`/`D(int)`
    两个工厂（`Assembler::ldr(Register,int64_t)` 的 switch 本就有 S/D 分支却一直缺工厂，另两个分支永不可达）；
    `source/core/assembler/assembler-arm64.h` 补 `void load_store(LoadStoreOp, const CPURegister&, const MemOperand&)`
    （旧 `ldr(rt, src)` 写死 `OP_X(LDR)`，只能做 64 位通用寄存器载入；**命名刻意避开 `ldr`**，否则与两个既有
    重载产生歧义）；`source/InstructionRelocation/arm64/InstructionRelocationARM64.cc` 新增
    `ldr_literal_load_target()` 覆盖全部 7 种变体、把 `UNIMPLEMENTED()` 换成 `return -1`、`GenRelocateCode()`
    判返回值与 `ctx.relocated == nullptr` 后 `relocated->reset(0, 0)`。
    **两个必须记住的坑**：① PRFM 的 Rt 位域放的是 `prfop` 不是寄存器号，但 `LoadStore` 写的正是同一段位域，
    所以把 code 原样传进去就精确复现；② 重定位后指令已不在原址，PC 相对偏移失效，**所有变体（含 PRFM）
    都必须 `_ Mov(TMP_REG_0, dst_vmaddr)` 重算地址再 `[TMP_REG_0+0]` 载入**，照抄原指令会读到错位置。
    另：simd 用 `CPURegister::S()/D()` 限定名、通用寄存器用 `W()/X()/Q()` 宏 —— `registers-arm64.h:148-150`
    有 `#define W(code) CPURegister::W(code)` 这类宏，写成 `CPURegister::W(code)` 会被展开成
    `CPURegister::CPURegister::W(code)`（靠注入类名恰好能编译，但别依赖这种巧合）。
    **失败链是闭合的**：`reset(0,0)` → `InterceptRouting::GenerateRelocatedCode()` 只看 `relocated_->size == 0`
    判失败 → `DobbyInstrument` 返回 `RS_FAILED` → `syscall_hook.cpp:instrument_with_checks` 早已处理
    `RT_SUCCESS` 以外的情况。`relo_relocate` 现在有两个失败源（认不出的指令、`allocateExecBlock` 返回空指针），
    两者都走这条路，**不要再改回 `UNIMPLEMENTED()`**。
13. **`ComponentInfo.applicationInfo` 绝对不能是 null（跨 binder 必崩）**。`PackageInfo` 过 AIDL 时
    `writeTypedArray` 会逐个 `ComponentInfo.writeToParcel`，而它第一句就是
    `applicationInfo.writeToParcel(dest, flags)` —— 从 android-5.1.1 到 android-37.0 **没有任何一个
    版本判空**（`dumpBack` 里那个 `if (applicationInfo != null)` 只保护 dump）。`0.7.14`（`c4deefd`）
    的 `PackageManagerCompat.stripComponentApplicationInfo()` 为了压体积把这个字段置 null，于是
    **任何带 `GET_ACTIVITIES`/`GET_RECEIVERS`/`GET_SERVICES` 的 `getPackageInfo` 都会在服务端序列化阶段抛
    NPE**：`Binder.execTransact` 捕获后 `reply.writeException(e)`，客户端 `readException()` 再构造成
    同名 NPE，栈顶落在 `Parcel.createExceptionOrNull`，看起来像客户端自己崩的（实测
    `com.netease.androidcrashhandler.util.CUtil.getVersionName` 直接杀掉 Minecraft PE 启动）。
    **现行做法**：`shareComponentApplicationInfo()` 把所有组件的 `applicationInfo` 指向
    `PackageInfo.applicationInfo` **同一个实例**。Android 11(API 30)+ 的
    `ApplicationInfo.writeToParcel` 首行有 `dest.maybeWriteSquashed(this)`（`PackageInfo` 自己在开头
    `allowSquashing()`），所以 2098 份副本压成 1 份 + 每个 4 字节回指；API 23~29 没有 squash，退化成
    整份写（与 AOSP 原生 `PackageParser.generateActivityInfo` 行为一致，不崩）。
    **别再引入的写法**：① 置 null（必崩）；② 每组件 `new ApplicationInfo(...)`（squash 按实例身份去重，
    新实例等于没去重，体积回到 2.9MB）；③ 依赖 `equals/hashCode` 去重（这几个类都没重写）。
    另外 `generateApplicationInfo()` 里「host `getApplicationInfo` 失败就 `return null`」也已去掉，
    改为 `catch (Throwable)` + `ai.uid = Process.myUid()` 兜底；`generateComponentApplicationInfo()`
    保证组件级调用永不返回 null（必要时用 `fallbackApplicationInfo()` 造最小壳）。
    **已知残留**：API 23~29 没有 squash，极端包（数千组件）仍可能撞 1MB binder 限制得到
    `FAILED BINDER TRANSACTION` —— 这是 `c4deefd` 之前就存在的旧限制，**不能再用「置 null 换体积」来修**；
    真要解决只能限制返回的组件数或分批取。
14. **service 侧源码必须留在 `Bcore/src/main/jni/link/`，不能挪回 box-native**（`0.8.21` 后的目录约定）：
    `link_service.*` / `link_ancestry.*` 只编进 `libbmlink.so`，而 box-native 的 `link/` 只放访客侧
    与两端共用源码。若把 service 文件放回去，`Bcore/src/main/jni/CMakeLists.txt` 的
    `target_include_directories` 三个根会解析不到 `link/link_service.h`；反过来把共用头
    （`link_protocol.h` / `link_wire.h` / `link_socket.*` / `link_shm.*` / `link_registry.*`）
    搬到宿主模块也会让 `libvmpreload.so` 断供 —— 两个 .so 各编一份是靠同一份源码保证版本一致的。
15. **`BProcessManager.startProcessIfNeedLocked` 的锁范围是冷启动关键路径（已修）**。
    历史写法把 `initLock.block()` 与 `initProcessL()` **都放在 `mProcessLock` 里**，而
    `initProcessL` 同步 bind 访客的 `_VM_|_init_process_`，访客侧 `BClient.initProcess` 又会调
    `VMCore.setVPID` → native link 注册 → `:black` 的 `LinkEncapsulation.resolveByVpid` →
    `findProcessByVpid`，**要的正是同一把 `mProcessLock`** → 自锁。表现是访客启动凭空多 3 秒，
    日志三行完全对齐：`link-sock: request 1 to pid N timed out`（800ms 读不到注册回包）→
    `link: clientconfig not received within 3000 ms` → `Long monitor contention ... 
    startProcessIfNeedLocked(BProcessManager.java:112) ... for 3.012s`；锁一放开注册立刻成功。
    **规则**：`mProcessLock` 只保护两张索引的读写，**任何 binder / provider / 系统服务调用、
    `ConditionVariable.block()`、`Process.killProcess`、link socket 请求都必须在锁外**。
    现值：登记在锁内（`newRecordLocked`），`initLock.block()` 与 `initProcessL` 在锁外；等待方
    醒来若发现 `client == null` 说明初始化方失败，重新进来接管。配套新增 `ProcessRecord.initializing`
    —— 只有它为 true 时等 `initLock` 才有意义，否则是"已登记但没人唤醒"的陈旧记录，直接接管并
    `open()` 旧闸门放行还挂在上面的等待者（失败路径以前根本不 `open`，`initProcessL` 抛异常时
    调用者会永久阻塞）。`killAllByPackageName` / `killPackageAsUser` / `onProcessDie` 的
    `record.kill()` 同样挪到锁外（注释早就这么写，代码没做到）。另外 `:pN` 的 pid 改由访客在
    provider 回包里自报（`_VM_|_client_pid_`），不再每次 `getRunningAppProcesses()` 全量枚举。
    排查同类问题时，先搜「`synchronized (mProcessLock)` 之外的慢调用有没有被包进去」。

16. **`shadowhook_init failed: 12 - Init linker mod failed` ≠ 「配置里开了 shadowhook」**（已修）。
    现象：每个进程启动都刷三行 `shadowhook_tag: shadowhook init(...) , init-errno: 12, real-init: yes`
    → `hook backend: shadowhook_init failed: 12 - Init linker mod failed` → `PLT hook disabled`
    → `preload: PLT hook backend is unavailable; continuing with the inline backend (dobby) only`，
    但 `hook_config.h` 里 `kInlineFramework = kDobby`、`kPltFramework = kBytehook`，**根本没人启用
    ShadowHook 的 inline 腿**。原因：`bytehook_backend.cpp` 的 `ensure_initialized()` 必须先
    `shadowhook_prepare()` —— ByteHook 1.1.x 的「自动 hook 新加载的 so」完全建立在 ShadowHook 的
    dl-init/dl-fini 监视上（`bh_task_manager.c` 直接 `shadowhook_register_dl_init_callback`，
    `libbytehook.so` 的 `DT_NEEDED` 里也有 `libshadowhook.so`）。所以 **PLT 腿 = ShadowHook 的 linker
    模块**，它一失败整条 PLT 腿就废，普通符号全部静默退回 Dobby inline（功能还能跑，代价是改代码页、
    island 耗尽、rwxp 页权限这些问题全部复发）。
    errno 12 只有一个来源：`shadowhook.c` 的 `if (0 != sh_linker_init()) GOTO_END(INIT_LINKER)`。
    `sh_linker_init()` 三步都可能失败，**先看新版日志里的第二条 LOGE 判定是哪一种**（为此
    `shadowhook_prepare()` 现在会在 init 期间把 debuggable 打开，把 libshadowhook 自己的
    `linker: ... FAILED` 诊断打出来，结束后恢复）：
    a. `dlopen("libshadowhook_nothing.so")` 找不到 —— 这是**最常见的真因**。ShadowHook 2.0 用它
       触发 linker 的 soinfo 布局扫描（load_bias/name/phdr/phnum/constructors_called 偏移全靠这次
       加载扫描确定），拿不到就整条失败。该库由 ShadowHook AAR 附带（1112 字节空壳，**不能删**），
       但访客进程的搜索路径只有 `LD_LIBRARY_PATH`(=shim 目录)+系统目录，原来
       `io/exec_shim.cpp` 的 `kShimLibraries[]` **漏了它** → 访客/`LD_PRELOAD` 场景必然失败。
       已补进 `SHIM_LIBRARIES`、`HIDDEN_LIBRARIES`；
       并在 `shadowhook_prepare()` 里先「按名 dlopen，失败则按 `dladdr(自己)` 的目录拼绝对路径
       dlopen」预加载一次（句柄故意不 dlclose），让库内那次按名查找必定命中（bionic 按名查找会先
       在已加载库的 soname 里匹配）。
    b. 系统 linker 不是 AArch64（Houdini / 32 位兼容层）→ `sh_linker_check_arch()` 拒绝。进程内
       无法修，只能接受「纯 inline」。
    c. linker 的 soinfo 布局扫描失败（新 Android 改了 `call_constructors` 附近字段）→ 只能等
       ShadowHook 升级；本项目已固定在 2.0.1（Maven 上的 latest）。
    **不要**用「把 `kPltFramework` 改成 `kNone`」来消这条日志 —— 那会连 ByteHook 一起关掉，io 表
    ~100 个符号全部退化成 inline，正是 `0.8.10` 冷启动 SIGSEGV 的配置。

17. **虚拟空间里「pm 拿不到已安装应用」= 参数解码器错位，不是数据源问题**（本版已修）。
    现象：访客里 `PackageManager.getInstalledApplications()` 只有自己、
    `getActivityInfo(自己的组件)` 抛 `NameNotFoundException`、桌面类访客 `LauncherApps.getActivityList()` 全空。
    **根因不在服务端**：`BPackageManagerService` 一直有数据，错在客户端 `BinderInvocationStubX` 的
    Parcel 解码 —— 它把 `ComponentName`/`Intent` 直接交给 `CREATOR.createFromParcel()`，**没跳过 AIDL
    `writeTypedObject` 的 presence int**，参数整体前移 4 字节，末尾 `dataPosition()==dataSize()`
    校验必然失败，于是安静地退化成「纯转发」→ 真实 PMS 不认识虚拟包 → 上述症状。
    同时旧代码「hook 返回 null」与「hook 没处理」不可区分（`if (result != null)`），无法表达
    「正确答案就是 null」；结果按**运行时类型**回写（声明 `void` 的多写一个 int、声明 `List<String>`
    的写成 ParceledListSlice），客户端整条 reply 错位。
    **同类的第二个坑：`replaceFirstAppPkg` 改错了参数**。`LauncherAppsStub.invoke()` 原本对每个
    事务都调它，而 `ILauncherApps` 的签名是 `(callingPackage, 目标包名, ...)` —— 第一个「装着」的
    String 恰好就是**目标**包名，改成宿主包名后 hook 再也认不出「这次问的是虚拟应用」，
    又变回纯转发。改包名只能在**转发路径**上做（`forward()`），判断路径必须看原值。
**改法**：新增 `hook/AidlParcelCodec` 统一「按方法声明类型编解码 + 编码变体自协商」
    （Parcelable presence / Bundle typed 两种变体，命中后缓存在方法级 `MethodInfo`）；
    `BinderMethodHook` 增加 `returnsNullResult()` 区分「不拦截」与「拦截并返回 null」；
    `BinderInvocationStubX` 的 code→名字→Method→hook 全部预计算进 `ConcurrentHashMap`
    （原来每个事务一次 `getMethods()` 全类扫描），解析走 `appendFrom` 出来的 Parcel 副本
    （原来直接在调用方 data 上读，解码中途抛异常就把指针留在乱处）。
    **注意 `data` 指针语义**：`IPCThreadState::writeTransactionData()` 发出的长度是
    `Parcel::ipcDataSize() == max(mDataSize, mDataPos)`、缓冲区始终是 `mData`（偏移 0），
    所以「调用方把 dataPosition 推到末尾」**不影响**转发；显式 `setDataPosition(0)` 只是让状态收敛。
18. **`LitePackageManagerStub` 的 hook 必须按「守卫类型」分流，混用会打到宿主自己**（本版已修）。
    `checkCallerIsSameApp(pkg)` 类守卫换包名即可过；`checkCallerIsSystem()` / 只认 `MANAGE_*`
    权限的换包名无用，只能给类型正确的默认值。**最容易踩的是「会改状态」的三个接口**：
    `setPackageStoppedState(pkg, stopped, userId)`、`revokeRuntimePermission(pkg, perm, userId)`、
    `setApplicationEnabledSetting(pkg, state, flags, userId, callingPackage)` —— 第一个参数是
    「作用在谁身上」而不是 callingPackage，**改成宿主包名会停用/吊销宿主自己**（不可逆）。
    虚拟包在真实 PMS 里不存在、本来也无从停用，正确处理是对虚拟包 **no-op 假装成功**、
    其余包原样透传（见 `NoOpForVirtualHook`，它用 `ThreadLocal` 记录「本次是否命中虚拟包」，
    因为 `returnsNullResult()` 是方法级常量、无法按参数变化）。
    同理 `getSharedLibraries` 要用 `VirtualOnlyHook` 而不是全局空切片，否则宿主/系统应用的
    共享库查询也被抹掉；`getFlagsForUid`/`getPrivateFlagsForUid`/`isUidPrivileged` **不要** hook
    （入参是 uid 不是包名，访客与宿主同 uid，一律回答 0/false 会改错宿主的标志位）。
19. **`getNameForUid` 与 `getPackagesForUid` 的返回类型不同，不能共用一个 hook**（本版已修）。
    前者声明 `String`（单包名），后者声明 `String[]`。旧实现共用「返回 `String[]`」的 hook，
    按声明类型回写时 `String[]` 被 `String.valueOf()` 成 `"[Ljava.lang.String;@1f2a"`，
    访客任何一次 `PackageManager.getNameForUid()` 都拿到垃圾串。AIDL 里三个名字要分清：
    `getPackagesForUid(int)→String[]`、`getNameForUid(int)→String`、`getNamesForUids(int[])→String[]`
    （旧的 `getNamesForUid` 是笔误，那个方法**不存在**，注册了也永远不命中）。
20. **`addMethodHook` 是 `Map.put`：同名重复注册会静默覆盖，且「看起来注册成功」**。
    本版清掉三处：`LocationManagerStub` 的 `addNmeaListener`/`removeNmeaListener`
    （`NmeaMethodHook` 之后又被 `FakeOrForwardMethodHook` 覆盖 → `FakeLocationDispatcher`
    永远收不到 `addNmea`，伪造 NMEA 一条都发不出去）、`ISmsStub` 的 13 个 `*ForSubscriber`
    （M- 只调无 subscriber 重载，那些是死注册）、`HookManager` 里重复的 `addInjector(new JobServiceStub())`
    （第二个会把第一个覆盖掉，等于凭空多构造一个 Stub 并重复注入、套两层代理）。
    顺带把 `ISmsStub` 另外两个分支删了：模块 `minSdk = 23`（见根 `build.gradle:42`），
    `>= LOLLIPOP` / `>= JELLY_BEAN_MR2` 两支永远不可达，留着只会让「同名注册」审计报假阳性。
    **排查手法**：对每个 stub 用正则抽 `addMethodHook("name"` + `addMethodHook(new X("name")`
    两项，检查同名出现次数。
21. **`InvocationBridgeBinder` 与 `BinderInvocationStubX` 共用 `AidlParcelCodec`**（本版重构）。
    两者原先各有一份 `readArgs/readValue/writeResult` 副本，修一边另一边还是错的。
    另外 `InvocationBridgeBinder` 现在走 `ClassInvocationStub.invoke()` 而不是直接
    `getMethodHookFor()` —— 后者只解决 hook 查找，`afterHook` 与 hook 内部异常的兜底都会丢；
    hook 抛异常时按 AIDL 约定 `reply.writeException()`，**不要**转发一份 `data`（那时指针已在
    末尾或已被消费，对端会解出全零参数）。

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
- `.tmp/` 其它：`termux-app/`（Termux 源码）、`guest/`（酷我安装包，加固壳，**不含 libostar.so**，
  运行时释放）、`bt_kuwo.txt`（2026-10-20 tombstone）、`sdk/`、`agp*/`、一堆 AOSP 单文件摘录。
- ⚠️ `.tmp/status.md` 属**另一个 dsh-mobile 项目**，与本仓库无关，**不要读**。

**设备（2026-11-01 实测可用）**
- `adb devices` → `3b06d9d6  device`；`Android 16 / API 36 / arm64-v8a`。
  （旧记录里「本机无 adb 设备」已过期。）
- 网络：`web_fetch`/`web_search` 常因策略失败（`non-public IP`），但 `curl` 可直接访问
  `android.googlesource.com`（`?format=TEXT` 返回 base64，需 `base64 -d`）。

**proguard / R8 结构（`0.8.00` 起，全项目只有两份规则文件）**
- `gradle/consumer-rules.pro`（25 行）= **唯一框架规则**，经 5 个库模块的
  `consumerProguardFiles` 打进各自 AAR，app release 再显式引用一次。
  keep 清单按「为什么」分组：插件 ABI（`client.plugins.**`/`lsplant.**`/`hook.BinderProxy`/`dexkit.**`）、
  JNI 锚点（`client.VMCore`）、按字符串拼类名（`client.stub.**`）、反射镜像（`mirror.**`）、
  android-mirror 自己编译的 `android.{accounts,app,content,database,location,net,os}.**` 与
  `com.android.internal.**`、框架 AIDL/实体（`server.**`/`entity.**`）、`hook.provider.**`。
  另有 `-keepattributes *Annotation*,Signature,InnerClasses,EnclosingMethod`
  （Annotation 给 `RefMethod` 的 `MethodParams` 判定、Signature 给 `BlackManager#getTClass()`）。
- `app/proguard-rules.pro`（8 行）：只放宿主 UI 规则 + `-dontwarn **`（大量「只在特定 ROM 才有」的类
  被反射/镜像访问，R8 的 Missing class 警告会中断构建）。
- `app/build.gradle`：debug `minifyEnabled false`（保留类名，插件可直接对 debug 包调试）；
  release `minifyEnabled true`（**全项目唯一开 R8 的地方**），`shrinkResources` 刻意没开。
- 已删：`Bcore/{,box-client,box-share,android-mirror}/consumer-rules.pro`、`Bcore/proguard-rules.pro`、
  `Bcore/android-mirror/proguard-rules.pro`（原来 3 份 913 字节完全相同、无条件 keep `xin.micro.**`，
  等于混淆形同虚设；而所有模块 `minifyEnabled` 都是 false，规则从未生效）。
- JNI 侧全仓只有两处 `FindClass`：`xin/micro/blackbox/client/VMCore` 与 `android/os/Build`。
- 框架自身**没有** `Class.forName("xin.micro...")`；唯三字符串类名在 `StubManifest.java:36,40,44`。
- `hook.proxies.**` **不需要**整包 keep：`HookManager.injectAll()` 全是 `new XxxStub()` 显式构造。
  ⚠️ `consumerProguardFiles` 现在挂在 **5 个**库模块上（`Bcore`、`box-client`、`box-share`、
  `box-native`、`android-mirror`），`app` release 再显式引用一次。

**仓库里两个容易误判的坑**
- 根 `.gitignore` 与 `Bcore/.gitignore` 的**第一行是 `@@ -0,0 +1,84 @@`**（一次 patch 应用残留的
  diff 头被当成文件内容提交了）。它只会被当成一条无意义的忽略模式，不影响构建，**不用修**；
  但编辑这两个文件时别把这一行当成分隔符删掉后顺手重构，改动越少越好。
- `Bcore/bin/` 是**被 `bin/` 规则忽略的旧源码副本**（里面还有早已不存在的 `pine-core` 模块和
  老版 `consumer-rules.pro`）。`grep`/`glob` 很容易命中它，看到 `Bcore/bin/...` 的路径
  **一律当噪音忽略**，真源码在 `Bcore/` 下的同名模块里。

---

## 8. 变更记录（只记「改了什么 / 为什么」，过程不复述）

| 版本 | commit | 内容 |
|---|---|---|
| 0.9.5-W | 待提交 | **feat/refactor: Process 管理升级 —— ClientConfig 精简 + 父 vpid 分发 + 移除 probe/vat_native 对抗 + 清理 BOX_*_ 环境变量**。需求（四条）：① `ClientConfig` 概念混乱（vuid/vpid/userid 混用），要评估 `baseVUid`；② 增加父 vpid，虚拟应用本身无父 vpid 时为 -1；③ 来自 vmpreload 的进程会上报父 vpid，服务端要为它分配 vpid 并生成 clientconfig；④ 移除对 `libvat_native.so` 的针对性检测对抗（检测方 so 现在随机名/多个/可能寄存匿名可执行内存，已无必要）；⑤ 移除全仓 `BOX_IO_`/`BOX_VM_`/`BOX_HIDE_` 环境变量相关内容（含文档）。**① ClientConfig / ProcessRecord 精简**：`entity/ClientConfig.java` 只剩 6 个字段 `packageName / processName / vpid / parentVpid(-1) / vuid / userId`。删 `uid`（与 `vuid` 恒等：服务端历史上 `app.uid = vuid`，且虚拟进程真身以宿主 uid 运行）、删 `baseVUid`（= `BUserHandle.getAppId(info.uid)`，客户端用 `BUserHandle.getAppId(Process.myUid())` 就能算出来，只有两个老的 ReplaceUid hook 用过它）、删 `token`（死的 `IBinder`，客户端一次都没读过）。`ProcessRecord` 同步删 `uid`/`baseVUid`，加 `public int parentVpid = -1;` 与 `isGuestRoot()`。`BClient` 删 `getUid()`/`getBaseVUid()`、加 `getParentVPid()`；`LitePackageManagerStub`/`ReplaceBinderHooks`/`MethodParameterUtils`/`ReplaceUidMethodHook`/`ReplaceLastUidMethodHook` 里成对的 `uid == getVuid() || uid == getUid()` 白名单合并为一项，宿主 appId 改用 `BUserHandle.getAppId(Process.myUid())`。**② 父 vpid + 子孙进程分配**：`StubManifest` 加 `CHILD_VPID_START = FREE_COUNT`（100），子孙进程单开一个池子、不再占 0..99 的 stub 槽位。`BProcessManager` 新增 `createChildProcess(parentVpid, pid)`（查父记录 → 摘同 pid 旧子孙 → `getUsingChildVPidL()` 分配 → 只进 `mPidsSelfLocked`，**不进 `mProcessMap`**，否则同名会顶掉父记录）、`onLinkClientGone(pid)`（回收子孙记录，主进程交给 binder 死亡回调）、`getUsingChildVPidL()`、`removeIndexesLocked()`；`killPackageAsUser` 改为按 vuid 遍历平表（含子孙）。**③ link 协议 v3 → v4**：`kSockRegister` in 增加 `i32 isChild`（0 = 报自己的 vpid，1 = 报**父进程**的 vpid，service 现分配）；`ClientInfo` 去掉 `uid`/`baseVUid`、加 `parentVpid`（默认 `kRootParentVpid = -1`）；`LibrarySets` 去掉 probes 桶。客户端 `link_client.cpp` 的 `prepare_state(vpid, is_child)`、`preload_init()` 读到 `BOX_VPID` 即 `is_child=true / report_as_child=true`、`set_vpid()` 则是 `false`；`link_socket.cpp` 的 `client_start(seed, report_as_child, ...)`、fork 子进程重置状态时 `report_as_child = true`（继承来的是父的 vpid）、注册成功后用回包里的 `identity.vpid/parentVpid` 覆写 seed。服务端 `link_service.{h,cpp}` 新增 `ChildResolver`（`bool(*)(int32_t parent_vpid, int32_t pid, ClientInfo*, RemoteConfig*)`）与 `ClientGone` 回调；`handle_register` 去掉 `peer_uid` 参数（内核 `getuid()` 就是宿主 uid，无用），`isChild != 0` 直接走 ChildResolver，三级解析出 `vpid < 0 && parentVpid >= 0` 时也走子进程分配；`on_peer_gone` 回调 Java。JNI `bmlink.cpp` 新增 `java_resolve_child` / `java_client_gone`、抽出 `parse_identity_array`（统一 9 段 `{vpid,parentVpid,vuid,userId,packageName,processName,internalPrefix,externalPrefix,hostPackage}`），`resolveClient` 5 段 → 4 段，快照格式改 `pid,vpid,parentVpid,vuid,userId,packageName,processName`（Java 侧 `BLinkManagerService.FIELD_*` / `BLinkManager.Client` / `LinkProcess` 同步）。`LinkEncapsulation` 新增 `@Keep resolveChild(int,int)` 与 `onClientGone(int)`。`gradle/consumer-rules.pro` 里 link 段的类名同步到 `server.link.*`。**④ 移除 probe/vat_native 对抗**：删 `LibrarySets.has_probes/probes`、`kBootstrapProbeModules`、`is_probe_module`/`probe_count`/`probe_at`、`link_protocol.h` 的 `kLibrarySetProbes`、`nSetLibrarySets` 的第 5 个参数、`LinkEncapsulation.PROBE_MODULES`；`hide/hide_policy.h` 的 8 位掩码收回 7 位（删 `kHideProbeModule`，`kHideModuleDisguise` 由 `1<<5` 提到 `1<<4`），`hide_policy.cpp` 整文件重写为只保留 `set_hide_features` 一个入口（删掉名字别名表、spec 解析器、`parse_hide_features`、`hide_feature_name` —— 它们全仓已无调用者）；`phdr_hider.cpp` 删 `is_probe_module()` 与 `filtered_callback` 的整条跳过分支；`hide_init.cpp` 的 phdr hider 安装条件只判 `kHideModuleDisguise`。crc 侧只把注释里绑定的 `libvat_native.so` 名字泛化成「检测方的 CRC 自检」（`instrument_probe_modules` / `on_probe_svc_site` 是泛指检测方模块的命名，保留）。**⑤ 清理 BOX_*_ 环境变量**：全仓 `getenv` 只剩 `preload.cpp::is_enabled()` 与 `link/link_client.cpp::resolve_vpid()` 两处，读的都是 `box::kVpidEnvName`。`io/exec_env.cpp` 删掉 `name_has_prefix()` 与 `BOX_IO_`/`BOX_VM_`/`BOX_HIDE_` 前缀过滤（只留丢弃旧 `BOX_VPID` 的一支），下发项只剩 `BOX_VPID` + `LD_LIBRARY_PATH`/`LD_PRELOAD`（`kInjectedEnvEntries = 4`）。`vm_vpid.h` 头注释重写（exec 出去的子进程只知道父 vpid）。其余 `io/io_hook.h`、`io/hooks_exec.cpp`、`syscall/logic.md`、`syscall/BinarySyscallFinder.cpp`、`vmcore.cpp` 的过期注释一并清掉。文档 `docs/link.md`、`docs/struct/{00-overview,10-modules,20-java,30-native,50-guides,90-reference}/**` 全面同步（协议表 / ClientInfo / 身份解析图 / 四份名单 / hide 位表 / env 总表 / 类名 `LinkManager` → `LinkEncapsulation`），并删除已落地的设计稿 `docs/new-native.md`。**未改**：CMake 变量 `BOX_*_SOURCES` 与头文件 include guard `BOX_*_H` 不是环境变量；`Bcore/bin/` 是被忽略的旧源码副本；`crc` 的 `instrument_probe_modules` 等泛化命名。按 AGENTS.md 未编译/未运行/未测试。 |
| 0.9.4-W | 待提交 | **fix/feat: `proxies/pm` 维护 —— 修「pm 拿不到虚拟空间内已安装应用」+ 补 stub + 热路径优化**。**① 根因（最关键）**：`BinderInvocationStubX` 的参数解码没跳 AIDL `writeTypedObject` 的 presence int，`ComponentName`/`Intent` 类参数整体错位 4 字节 → 末尾校验失败 → `getActivityInfo`/`getServiceInfo`/`getReceiverInfo`/`getProviderInfo` 全部静默退化成转发 → 真实 PMS 不认识虚拟包 → 访客查不到自己的组件与应用。**改**：新增 `hook/AidlParcelCodec`（按方法声明类型编解码 + Parcelable-presence / Bundle-typed 两种变体自协商，命中后缓存在方法级 `MethodInfo`；泛型 `List` 按元素类型选 `writeStringList`/`writeTypedList`/`writeList`；`void` 不写任何东西）；`BinderMethodHook` 增 `returnsNullResult()` 区分「不拦截」与「拦截并返回 null」；`BinderInvocationStubX` 重写（code→名字、名字→`Method`、hook 表全部预计算进 `ConcurrentHashMap`；去掉每事务 `Log.d` 与 `getMethods()` 全类扫描；解析改用 `appendFrom` 副本，不再污染调用方 Parcel；非 `transact` 的 IBinder 方法转发给 `baseBinder` 而不是 `IInterface`；hook 抛异常时 `writeException`）。**② `LitePackageManagerStub` 重写**：`getNameForUid`（声明 `String`）与 `getPackagesForUid`（`String[]`）拆开——共用会让前者被写成 `[Ljava.lang.String;@...`；`getInstalledPackages`/`getInstalledApplications`/`getAllPackages` 改为「虚拟 + 真实」合并去重（原来只返回虚拟列表，宿主与系统应用被整体抹掉，而 `queryIntentActivities` 又走合并，两者数量自相矛盾）；补 `getPackageInfoVersioned`（Android 14+ `getPackageInfo` 的真实入口）、`getAllPackages`、`getPackagesForUid`、`getNameForUid`、`getNamesForUids`、`getComponentEnabledSetting`/`getApplicationEnabledSetting`（虚拟包恒 `ENABLED`，`DEFAULT` 会被启动器判成已停用）、`getInstallSourceInfo`、`getTargetSdkVersion`、`getPackagesHoldingPermissions`、`queryIntentServices`/`queryIntentContentProviders`、`isPackageStoppedForUser`/`isPackageQuarantinedForUser`/`isPackageSuspendedForUser`、`checkSignatures`/`checkUidSignatures`、`canForwardTo`、`isPackageAvailable`；`setPackageStoppedState`/`revokeRuntimePermission`/`setApplicationEnabledSetting` 改用 `NoOpForVirtualHook`（这三个的第一个参数是「作用在谁身上」，改成宿主包名会停用/吊销宿主自己）；`getSharedLibraries`/`getDeclaredSharedLibraries` 用 `VirtualOnlyHook`（原来全局空切片会抹掉宿主与系统应用的共享库）；`getFlagsForUid`/`getPrivateFlagsForUid`/`isUidPrivileged` 不 hook（入参是 uid、访客与宿主同 uid）。**③ 热路径**：`BPackageManager.isInstalled()`（`MethodParameterUtils.replaceFirstAppPkg` 对每个 String 参数都要问一次，`queryIntentActivities` 一次十几个参数、每秒几十次）加进程内正/负结果缓存 `sInstalledCache`/`sNotInstalledCache` + `invalidateInstalledCache()`，在 `installPackageAsUser`/`uninstallPackage*`/`crash(DeadObjectException)`/`getService()` 重连时失效；新增 `queryIntentServices(Intent,long,String,int)`（服务端 AIDL 只有 long 版且没有 resolvedType 参数）。**④ 新 stub**：`pm/LauncherAppsStub` 从「零 hook」补到 `getLauncherActivities`/`resolveLauncherActivityInternal`/`resolveActivity`(≤11)/`isPackageEnabled`/`isActivityEnabled`/`getApplicationInfo`/`shouldHideFromSuggestions`（`v.getLauncherActivities` 的元素类型在 S 前后不同：≤11 是 `ResolveInfo`、12+ 是 @hide 的 `LauncherActivityInfoInternal`，后者逐版本试构造签名；同时删掉 `invoke()` 里统一调用的 `replaceFirstAppPkg`，它改坏了目标包名）；`pm/ShortcutManagerStub` 改为「虚拟包给空/合理值、写接口假装成功但**不**改包名」（原来 `replaceAllAppPkg` 会把宿主自己的动态快捷方式污染，`createShortcutResultIntent` 还返回裸 `Intent` 让调用方 NPE）；新增 `app/RoleManagerStub`（默认浏览器/短信/桌面，`isRoleHeld` 原本恒 false 或 `SecurityException`）、`wallpaper/WallpaperManagerStub`（Android 14+ `isWallpaperSupported`/`isSetWallpaperAllowed` 恒 false → 「设为壁纸」永久禁用）、`vibrator/VibratorManagerStub`（S 起 `VibratorService` 被 `VibratorManagerService` 取代，`HookManager` 只对 `<S` 注册旧 stub，S+ 完全没人接管振动 → appops 按 (uid,opPkg) 对不上，静音振动或抛 `SecurityException`）；新增 mirror `android/os/IVibratorManagerService`。**⑤ 清理**：`pm/PackageManagerStub`（358 行死代码，reflect.Proxy 版，与 live 版会互相覆盖）改为 `@Deprecated` 空壳且不再 `implements IInjectHook`；`HookManager` 删掉的重复 `addInjector(new JobServiceStub())`；`LocationManagerStub` 删掉覆盖 `NmeaMethodHook` 的 `FakeOrForwardMethodHook` 注册（`FakeLocationDispatcher` 因此永远收不到 `addNmea`）；`ISmsStub` 删 13 个死注册的 `*ForSubscriber`。按 AGENTS.md 未编译/未运行/未测试（本地用 `javac -cp` 做过类型检查）。详见 §5.5-17..21 |
| 0.9.3-W2 | 待提交 | **feat: 框架自有 so 名单收敛到 link service 统一下发（消除四处硬编码）**。需求：「当前很多 hide 的 so 都硬编码，配置在 Link Service 中统一下发」。原先同一批库名散落在四处：`hook/self_libraries.h` 的 `kSelfLibraries`（8 项 so 全名）、`hide/hide_init.cpp` 的 `kHiddenLibraries`（8 项短名）、`io/exec_shim.cpp` 的 `kShimLibraries`（6 项 so 全名）、Java 侧 `LinkManager.DEFAULT_HIDDEN_LIBRARIES`（9 项短名，多一个 `bmlink`）；另有三份重复的「框架自有目录」（`/virtual/cache/` `/virtual/system/` `/files/.shim/`）与一个写死的 `libvat_native.so`。漏改任一处 → PLT 后端给自己打 GOT 补丁 / syscall 把注入库当访客 so 插桩 / maps 里留下注入痕迹。**改**：① 新增 `box-native/src/main/jni/config/framework_config.{h,cpp}`（`BOX_CONFIG_SOURCES`，**只编进 vmpreload**，vmcore 经 DT_NEEDED 取符号，避免同进程两份全局快照）—— 五份表的定长不可变快照（`kMaxLibraries=64` / `kMaxDirectories=16`），查询 `is_self_library` / `is_hidden_library` / `is_owned_directory` / `is_probe_module` / `is_shim_library` + `*_count()` / `*_at()`，无锁无分配；`publish(LibrarySets)` 整份发布，`has_*` 标志区分「不动」与「清空」，`set_publish_listener` 供 PLT 后端补 ignore；编译期兜底表 `kBootstrap*` 只在 service 未下发时生效。② `hook/self_libraries.h` 瘦身为转发到 `box::config::is_self_library`。③ `hide/hide_init.cpp`、`io/exec_shim.cpp`、`hide/phdr_hider.cpp`（`is_probe_module` / `needs_disguise` 的自有目录判定）、`syscall/syscall_scan.cpp`（`is_framework_owned_directory`）、`hook/bytehook/bytehook_backend.cpp`（`caller_is_guest_so` 的自有目录 + `bytehook_add_ignore` 改为遍历 self 表）全部改为查 `box::config`。④ `link/link_hidden.cpp` 重写：只发布 + 接线两个 hide 挂点，删掉自己的 `g_entries[64]` 名字表（原 `matches_name`/`normalize` 移进 `box::config`），新增 `set_library_sets`。⑤ 协议：`kProtocolVersion` 2→3；注册回包 `i32 hasHidden` 改为 `i32 hasSets` + `LibrarySets`；新增 `kSockSetLibrarySets=9`；`link_wire.h` 增 `library_sets()` 编解码（**先写 presence 掩码 `kLibrarySet*`，只写置位的桶** —— 否则一次「只下发隐藏名单」会把对端的 self/shim 表清空）；`Registered` 回调签名改为收 `LibrarySets`；`link_socket.cpp` 的 `client_register` 同步。⑥ service 侧：`State.hidden_libraries/has_hidden_libraries` 换成 `box::config::LibrarySets library_sets`，新增 `service_set_library_sets` + `push_library_sets_to`（`kSockSetLibrarySets`）+ `merge_library_sets`；`service_set_hidden_libraries` 保留（只换 hidden 一桶）。⑦ `bmlink.cpp` 新增 JNI `nSetLibrarySets(hidden, self, shim, directories, probes)`（**null 桶 = 不下发，空数组 = 显式清空**）。⑧ Java：`LinkNative.setLibrarySets(...)` + `toArrayOrNull`；`LinkManager` 把 `DEFAULT_HIDDEN_LIBRARIES` 换成 `HIDDEN_LIBRARIES`/`SELF_LIBRARIES`/`SHIM_LIBRARIES`/`OWNED_DIRECTORIES`/`PROBE_MODULES` 五份只读表 + `pushLibrarySets()`（`init()` 里调用）+ `getDefaultHiddenLibraries()`；`setHiddenLibraries` 语义不变（只换 hidden 桶）。⑨ 文档：`docs/link.md`（协议表 / 版本 / 新增「框架名单」节）、`docs/struct/30-native/{02-hook-backend,03-io-redirect,04-hide,07-link-channel}.md`、`docs/struct/50-guides/02-hard-rules.md` 与本节 §4.2 / §4.7 同步。**未改**：`kShimLibraryName`（`libvmpreload.so` 是 shim 自身的名字常量，不是可配置清单）、`shadowhook_backend.cpp` 的 `kProbeLibraryName`（ShadowHook 自己的探测库）、`Bcore/bin/`（Pine 的 ART 模块清单，与本框架无关）。按 AGENTS.md 未编译/未运行/未测试。 |
| 0.9.3-W | 待提交 | **feat: `box-client` 新增 `client/managers/BLinkManager`** —— 需求：`managers` 里补 link 门面。此前 `ILinkManager` 只有 app 侧 `LinkRepository` 一份手写 `ProviderCall` 调用，宿主/访客进程内要用就得复制一遍。**改**：① 新增 `Bcore/box-client/src/main/java/xin/micro/blackbox/client/managers/BLinkManager.java`，`extends BlackManager<ILinkManager>`，注册名 `ServicesNames.LINK_MANAGER`；方法 `isReady()` / `getClients()`（`String[]`，空数组而非 null）/ `getClientCount()` / `getClientList()`（结构化，返回内部 `Client` 视图，字段常量 `FIELD_PID..FIELD_PROCESS_NAME` 与服务端 `BLinkManagerService.FIELD_*` 及 native 拼串顺序一致 —— **不直接 import 服务端常量，依赖方向是 Bcore→box-client，改一边要同步另一边**）/ `quit(pid)`（pid≤0 直接返回 0，广播走 `quitAll()`，与服务端 `quit(0)` 刻意不广播的语义对齐）/ `quitAll()` / `setHiddenLibraries(String...)` 与 `setHiddenLibraries(List)`（整份替换语义，沿用服务端）/ `invokeClient(pid, functionId, payload)` / `invalidate()`。② 所有 binder 调用同时 catch `RemoteException` 与 `RuntimeException`，异常时 `invalidate()`（`resetService()` + `ServicesMain.invalidate(LINK_MANAGER)`）—— 冻结（`Transaction failed because process frozen`）时 binder 仍 `isBinderAlive()==true`，只靠基类校验识别不出来。③ `BlackManager` 补 `protected void resetService()`（原先 `mService` 是 private 且无清理入口，子类无法丢弃缓存代理）。④ 文档：`docs/link.md`（客户端门面 + 相关文件）、`docs/struct/10-modules/box-client.md`、`docs/struct/20-java/02-server.md` 的 managers↔services 表把「（link 专用）」改成 `BLinkManager`。按 AGENTS.md 未编译/未运行/未测试。 |
| 0.8.33-W | 待提交 | **fix: `shadowhook init-errno 12 (Init linker mod failed)` → PLT 腿整体失效**。现象：每个进程（宿主 `:p0`、访客）启动都刷 `shadowhook init(... , init-errno: 12, real-init: yes)` → `hook backend: shadowhook_init failed: 12 - Init linker mod failed` → `PLT hook disabled` → `preload: PLT hook backend is unavailable; continuing with the inline backend (dobby) only`，而 `hook_config.h` 里 `kInlineFramework = kDobby` / `kPltFramework = kBytehook`，**没有人配置 ShadowHook 的 inline 腿**——用户因此以为「hook_config 里没启用 shadowhook，日志不该出现它」。**根因**：PLT 腿本身就是 ShadowHook —— ByteHook 1.1.x 的「自动 hook 新加载的 so」靠 `shadowhook_register_dl_init_callback`（`libbytehook.so` 的 `DT_NEEDED` 里也有 `libshadowhook.so`），所以 `bytehook_backend.cpp::ensure_initialized()` 必须先 `shadowhook_prepare()`。errno 12 只有一个来源：`shadowhook.c` 里 `if (0 != sh_linker_init()) GOTO_END(INIT_LINKER)`。`sh_linker_init()` 的最后一个动作是 `dlopen("libshadowhook_nothing.so", RTLD_NOW)`（靠这次加载触发 linker 的 soinfo 布局扫描），而 `io/exec_shim.cpp` 的 `kShimLibraries[]` **漏了这一份** → 访客/`LD_PRELOAD` 场景按名 dlopen 必然失败 → PLT 腿全灭，io 表 ~100 个普通符号静默退回 Dobby inline。**改**：① `kShimLibraries[]` 补 `libshadowhook_nothing.so`；② `shadowhook_prepare()` 先按名 dlopen 探测库，失败则按 `dladdr(自己)` 的目录拼绝对路径再 dlopen 一次（句柄不 dlclose），让它自己那次按名查找必定命中；③ 该次 init 传 `debuggable = true` 并在结束后 `shadowhook_set_debuggable(previous)` 恢复 —— libshadowhook 的诊断走 `SH_LOG_INFO/ERROR`，默认 SILENT，不打开就只剩 “init-errno: 12” 一行无法定位（注意 debuggable 必须在 `shadowhook_init` 调用时传入，事先 set 会被 init 覆盖）；④ errno 12 时按 `probe_ready` 打第二条 LOGE 区分「探测库拿不到」与「linker 架构不匹配 / soinfo 扫描失败」；INIT_SAFE / DISABLED 也各加一条；⑤ `hide/hide_init.cpp` 的 `kHiddenLibraries[]` 与 `LinkManager.DEFAULT_HIDDEN_LIBRARIES` 补 `shadowhook_nothing`（它确实会进进程）；⑥ **没有**改 `kPltFramework`（改成 `kNone` 会让 io 表全量 inline，正是 `0.8.10` 冷启动 SIGSEGV 的配置）。同步 `AGENTS_MEMORY.md` §5.5-16、`docs/struct/30-native/02-hook-backend.md`、`04-hide.md`、`docs/link.md`。按 AGENTS.md 未编译/未运行。 |
| 0.8.32-W-H | 待提交 | **feat: `Bcore/src/main/AndroidManifest.xml` 权限穷举（声明面拉满）**。需求：「能申请的所有权限尽力全部申请」。做法：不限手工列表，直接用本机 SDK 的权威来源生成 —— ① `android-37.0/android.jar` 的 `android.Manifest$permission` 常量表（353 条，SDK 公开常量）；② AOSP `core/res/AndroidManifest.xml`（frameworks/base main，1032 个 `<permission>` 声明，其中 `android.permission.*` 1004 条）；③ 手工维护的厂商/三方私有权限表（122 条，三星/华为/荣耀/小米/OPPO/vivo/魅族/联想/nubia/一加/JPush/腾讯/Google 等）。最终清单：`uses-permission` 从 201 条涨到 **1199 条**（去重后无重复），覆盖 ①②③ 全部名称（`WRITE_APN_SETTINGS` 原本被注释，这次一并启用）。插入位置：原 `#region Permission` 末尾（`<!-- #endregion -->` 之前），新开 `#region 全量权限（穷举）` 区块，按语义分组（公开补齐 / 公开但 signature 级 / AOSP 已声明但 SDK 未公开按前缀分桶 / AOSP 非 android 命名空间 / 厂商私有），组内按名字排序便于 diff。全部条目加 `tools:ignore="ProtectedPermissions"`（仅压 lint 告警，不影响行为）。**注意（别当 bug）**：① 声明 ≠ 授予，signature/privileged 权限普通应用申请也拿不到，声明只消除「宿主未声明 → 访客调用直接 SecurityException」这一类失败；② 未安装对应 App 的厂商权限名（如 `com.samsung.*`）系统直接忽略，不影响安装，但会让 `aapt2`/lint 的 UnusedPermission 提示变多；③ `MANAGE_DEVICE_POLICY_*` 是 A16+ 的 device policy 细粒度权限，Android 14 及更早系统不认识这些名字，同样只是忽略。按 AGENTS.md 未编译/未运行/未测试；仅 `xmllint --noout` 验证 XML 合法、`ElementTree` 解析校验 1199 条无重名、名称字符集合法。 |
| 0.8.32-W | 待提交 | **fix: `findMethodBestMatch` 误报 ambiguous 挡掉整个模块 + 类加载日志洪水**。真机日志：`NoSuchMethodError: ambiguous method java.lang.reflect.Method#setAccessible, use findMethodExact with parameter types`，从 `top.sacz.xphelper.base.BaseFinder` 反复抛出（每个 HookItem 一次）。**根因**：`XposedHelpers.callMethod(obj,"setAccessible",true)` 这类调用只给值不给签名，而 `AccessibleObject.setAccessible` 在 android.jar 里有**两个**重载（`(boolean)` + 静态 `(AccessibleObject[],boolean)`）；旧实现在「按名字找到多个」时直接抛 ambiguous，导致模块的 hook 全部失败（`[hook] 新增 0 个`）。**改**：① `findMethodBestMatch` 改为 api82 语义 —— 先按 Class 精确匹配，失败则沿继承链找「参数个数相同且每个实参可赋给形参」的第一个（`accepts()` + `isPrimitiveMatch()`，处理基本类型装箱：`Boolean.class != boolean.class`）；② `callMethod`/`callStaticMethod` 直接用**实参值**匹配（不再先转 `argTypes()` 成 Class，否则 `setAccessible(boolean)` 永远匹配不到），找不到时抛带参数列表的 `NoSuchMethodError`；③ 删除不再使用的 `argTypes()`。④ **日志洪水**：`XposedModuleClassLoader` 原来每加载一个类打一行 `class ... <- 模块 dex`，模块动辄上万类（okhttp/fastjson2/compose）把 logcat 淹掉；改为累计计数 + `getSummary()`，模块装载完只打一行「模块 dex 命中 N 个类，回退宿主 M 个」；为此 `XposedModuleClassLoader` 与其构造器/`getSummary()`/`getDexPaths()` 提为 public，`LoadedXposedModule` 增加 `setModuleClassLoader/getModuleClassLoader`。**验证**：用真实 JDK 的 `AccessibleObject`/`String`/`Object` 跑匹配逻辑单测式校验，`setAccessible(true)`、`setAccessible(arr,true)`、`substring(1)`、`equals("x")`、`wait(1,1)` 全部命中正确重载；`javac --release 21` 对全部 29 个源文件通过。按 AGENTS.md 未编译/未运行/未测试。 |
| 0.8.31-W | 待提交 | **fix: `XposedModuleClassLoader` 用 `getClassLoadingLock` 导致 AGP 编译失败**。报错 `找不到符号: 方法 getClassLoadingLock(String)` —— 该方法在 libcore 是 bootclasspath-only，**android.jar 里没有导出**。**改**：换成**按类名分片的静态锁表**（`LOAD_LOCKS` 16 把，`lockFor(name)` 用 `hashCode & 0x7fffffff % 16`），既能避免 `synchronized(this)` 的全局串行（加载 A 时可能触发加载 B），也不会随类数量增长。已用 android.jar 逐个核对本类用到的 ClassLoader 成员：`loadClass` / `findClass` / `findLoadedClass` / `resolveClass` 均在，`getClassLoadingLock` 确认缺失。**方法论教训（已写入 §3.7）**：`javac --release 21 -cp android.jar` **验证不到这类问题** —— JDK 21 下 `java.*` 从 JDK platform module 解析，android.jar 只作普通 classpath，而 AGP 把它当 bootclasspath；`-bootclasspath`/`-Xbootclasspath/p` 又与 `--release` 互斥（仅 `-source 8` 可用，但 8 不支持 lambda）。正确校验：解出 android.jar 的 `java/**/*.class` 再 `javap -p <文件>`（`javap -cp android.jar java.lang.X` 同样优先走 JDK，会误报 OK），与源码调用比对。按 AGENTS.md 未编译/未运行/未测试（编译由开发者执行）。 |
| 0.8.30-W | 待提交 | **fix: Kotlin 模块 NoSuchMethodError —— 模块类加载器改「框架父优先 + 模块子优先」+ 保留 kotlin API 名字**。真机日志：`initZygote`/`handleLoadPackage` 双双 `NoSuchMethodError: No static method e(Ljava/lang/Object;Ljava/lang/String;)V in class Lkotlin/jvm/internal/Intrinsics (declaration appears in .../base.apk)`，`[hook] 新增 0 个` 却打的是「加载完成」。**根因**：模块自带 R8 过的 kotlin stdlib（`Intrinsics.checkNotNull` → `e`），而 `DexClassLoader` 是 parent-first，宿主 APK 里那份同名类（混淆结果不同）先命中 → 模块调用点找不到方法。**改**：① 新增 `loader/XposedModuleClassLoader`（继承 `DexClassLoader`，重写 `loadClass`）：`de.robv.android.xposed.` / `xin.micro.blackbox.` / `java.` / `javax.` / `android.` / `dalvik.` / `com.android.` / `sun.` / `org.apache.http.` / `org.w3c.` / `org.xml.` / `org.json.` 前缀**父优先**（保证框架 ABI 唯一、模块自带 XposedBridge 不生效），其余先 `findClass` 再退回父加载器；并发用 `getClassLoadingLock(name)` 而非 `synchronized(this)`。② `XposedModuleLoader` 改用该加载器。③ `gradle/consumer-rules.pro` 补 kotlin keep：`kotlin.jvm.internal.**` / `kotlin.jvm.functions.**` / `kotlin.Metadata|Unit|Result|Pair|Triple|Lazy` / `kotlin.{ranges,text,collections,sequences,coroutines,properties,io,math}.**` / `kotlinx.coroutines.**` —— 子优先只救「模块打包了 kotlin」的情况，「不打包、直接用宿主那份」必须靠 keep，且**只有 release 包才会炸**。④ `XposedSupport`：新增 hook 数为 0 时改走 `stageError`，文案改「已装载但未生效…入口跑完了却没有注册任何 hook」；`XposedLog.stageError`/`e` 容忍 null throwable（避免打印无意义 null 栈）。**验证**：`javac --release 21 -Xlint:all` 对 box-xposed 全部 29 个源文件零警告通过。按 AGENTS.md 未编译/未运行/未测试。 |
| 0.8.29-W | 待提交 | **fix: Xposed 模块真机加载失败（writable dex + native 解压 EACCES）+ 消除 Bundle 噪音**。用户提供 logcat 实测日志，两个**互相独立**的根因：① `SecurityException: Writable dex file '…/cache/xposed/tim._3.3-release.apk' is not allowed.` —— ART 的 `DexFile.openDexFileNative` 一进来就 `access(W_OK)`，可写就拒；模块 APK 从外部推/导入后权限是 `0664`，而**插件系统对它的 dex 做过 chmod、模块这条路径漏了**。② 解 `lib/arm64-v8a/*.so` 时 `EACCES` —— 上次把 `.so` chmod 成 `0444`，这次 `new FileOutputStream(target)` 直接写不进去；更糟的是第一处异常 `throw` 掉了整个循环，一个无关的 `libandroidx.graphics.path.so` 失败导致**所有** native 库都没解出来。**改**：① `XposedModuleLoader.ensureReadableDex`：可写就 chmod `0444`，chmod 后仍可写就复制到 `cache/xposed/dex/<id>/`（新增 `XposedPaths.dexCopyDir`，**不能放 odex/** —— 那是 DexClassLoader 的 dex 输出目录，塞 `.apk` 会被 ART 当待优化产物扫）；`removeModule` 同步清理该目录。② `importModule` 落地后立刻 chmod `0444`，运行期兜底只作二道保险。③ `extractNativeLibraries` 改为：已存在且大小一致 → 跳过；否则先 `delete()` 再写；**单个 .so 失败只记日志继续**（不再中断整轮）；chmod 失败也降级为警告（能读就能 dlopen）。④ `XposedApkMetadata.metaString` 从 `Bundle.getString()` 改 `Bundle.get()`：typed getter 类型不符时会调 `typeWarning` 打一条带完整调用栈的 `W Bundle`，栈里全是本框架类名（用户日志第一段就是这个），看起来像错误但无害；改后彻底消失。**验证**：`javac --release 21 -Xlint:all` 对 box-xposed 全部 28 个源文件零警告通过。按 AGENTS.md 未编译/未运行/未测试。 |
| 0.8.28-W | 待提交 | **fix+feat: Xposed 模块「加载不了」—— 对齐 api82 签名 + 显示 API 版本 + 分阶段日志**。用户反馈有模块无法加载，要求显示模块 api 版本并加日志。**根因（最重要）**：模块 API 与真实 Xposed API 82 **不二进制兼容** —— `XposedBridge.getXposedVersion()` 返回过 `String`（api82 是 `int`）、`hookAllMethods`/`hookAllConstructors` 返回过 `int`（api82 是 `Set<Unhook>`）、**完全没有 `XposedHelpers.findAndHookMethod` 家族**（几乎每个模块第一行就是它）、缺 `XCallback` / `XCallback.Param` / 带类型参数的 `IXUnhook<T>` / `XPOSED_BRIDGE_VERSION`。模块按官方 jar 编译、调用点链接期绑定签名，对不上就 `NoSuchMethodError` → 现象正是「装了但完全不生效」。**改**：① 新增 `callbacks/XCallback`（含 `Param<T>` 与 5 个 PRIORITY 常量）；② `IXUnhook` 改成 **`IXUnhook<T>` 带 `getCallback()`**；③ `XC_MethodHook extends XCallback`，`Unhook implements IXUnhook<XC_MethodHook>`（构造改为 `(callback, member, runnable)`），`MethodHookParam extends XCallback.Param<Object>` 并补 `getResultOrThrowable()`/`getThrowable()`；④ `XC_LoadPackage.LoadPackageParam extends XCallback.Param`；⑤ `XposedBridge` 加 `XPOSED_BRIDGE_VERSION=82`、`getXposedVersion()` 改回 **int**、`hookAllMethods`/`hookAllConstructors` 改回 **`Set<Unhook>`**、补 `invokeOriginalMethod`(@Deprecated, 语义不完整)/`deoptimizeMethod`/`deoptimizeConstructor`(空实现)，框架标识另开 `getFrameworkName()`；⑥ `XposedHelpers` 补 **`findAndHookMethod(Class|String,...)` / `findAndHookConstructor(...)`**（`splitCallback` 校验最后一项是 `XC_MethodHook`，`typesWithoutCallback` 切掉回调再找方法）；⑦ `assets/xposed_init` 解析健壮化：去 UTF-8 BOM、行尾 `#` 注释、类名粗校验（`a.b.C` 形状，挡路径/空格/`.java`）；⑧ 日志加阶段前缀 `[config]/[scope]/[inspect]/[loader]/[hook]/[call]` + `XposedLog.describe()` 打异常链；`[scope]` 逐模块打印命中/跳过，`[hook]` 打印本次新增目标数（区分「跑了但没挂上」）；⑨ 管理侧新增 `manage/XposedApkMetadata`（`getPackageArchiveInfo` 读 `xposedminversion`，不加载代码）、`XposedModuleEntry` 加 `apiVersionText`/`diagnostic`、`XposedModuleInspector` 增 native 库与 dex 检测、`XposedModuleManager.getModules(Context)` 重载；⑩ UI 列表行加 API 版本与诊断行（高于 82 标黄「可能加载失败」），点击模块弹详情（ID/API/框架版本/状态/作用域/APK 大小/诊断/问题）+ 一键复制 + 抓日志提示。**踩过的坑**：`XCallback.java` 初版把 package 写成了 `de.robv.android.xposed`，编译期才发现；`invokeOriginalMethod` 的 `Constructor.newInstance` 会抛未声明的 `InstantiationException`，需包成 `IllegalArgumentException`；`Bundle.get` 在 API 33 起废弃，改用 `getString` + 退化分支。**验证**：`javac --release 21 -Xlint:all` 对 box-xposed 全部 28 个源文件零警告通过；app 侧两个类用临时 R/ViewBinding/BaseAdapter 桩编译通过。按 AGENTS.md 未编译/未运行/未测试。 |
| 0.8.27-W | 待提交 | **feat: app 侧 Xposed 模块管理界面**。需求：侧栏增加 Xposed 模块管理，可安装 / 启用停用 / 删除。**决策（用户拍板）**：① 入口加进现有溢出菜单 `menu_main.xml`，不新建 DrawerLayout；② 启停写回 `config.json` 的 `modules[].enabled`，**不改文件名**（与插件系统的 `.disable` 改名相反）。**改**：① box-xposed 新增 `config/XposedConfigJson`（管理用的**原样读写**：JSONObject 原地改、固定键序输出、`config.json.tmp` → `renameTo` 原子替换；`toPrettyString` 自序列化因为 Android JSONObject 底层 HashMap 键序不稳）；② 新增 `manage/`：`XposedModuleEntry`（+`State{OK,APK_MISSING,INVALID}`）、`XposedModuleInspector`（只读校验 `assets/xposed_init`，不加载代码）、`XposedModuleManager`（getModules/importModule/setModuleEnabled/removeModule/setModuleScope/getScopePackages/getScopeProcesses/deriveId）；③ `XposedConfigParser` 的 `ID_PATTERN`/`APK_PATTERN` 提为 public 供管理侧复用（装得进去的一定能被加载）；④ app 新增 `view/xposed/XposedManagerActivity`（Toolbar + 安装/刷新按钮行 + RecyclerView + 空态，风格同 `PluginManagerActivity`）、`XposedModuleAdapter`、`res/layout/item_xposed_module.xml`、26 条 `xposed_*` 字符串；`MainActivity` 溢出菜单项 `main_xposed` → 新 Activity，`AndroidManifest` 注册；⑤ `app/build.gradle` 显式加 `implementation project(':Bcore:box-xposed')`（box-client 是 implementation 依赖不传递）。手势与插件页一致：点击改作用域、长按删除、右侧开关启停。**坑**：`config.json` 损坏时必须弹框而不是显示空列表（空列表会诱导用户重新导入、覆盖原配置），`refreshModules()` 用 `configErrorDialogShowing` 防 `onResume` 叠弹框；`onCreate` 不再重复调 `refreshModules()`（`onResume` 必然紧随）。**验证**：`javac --release 21 -Xlint:all` 对 box-xposed 全部 26 个源文件零警告通过；app 侧两个新类用临时 R/ViewBinding/BaseAdapter 桩编译通过（真实 R 由 AGP 生成，本地无法全量编译 app）。按 AGENTS.md 未编译/未运行/未测试。 |
| 0.8.26-W | 待提交 | **feat: Xposed 支持（新增 `Bcore/box-xposed`，被 box-client 依赖）**。需求：模块 `Bcore/box-xposed`、client 依赖它、启动时加载 `cache/xposed/config.json`、确认作用域后加载 `cache/xposed/xxx.apk`。**改**：① 新 Gradle 模块 `:Bcore:box-xposed`（`settings.gradle` 加 `include`，`box-client/build.gradle` 加 `implementation`），依赖只有 `box-share` + `box-native`（反向会成环）。② 配置层 `config/`：`XposedConfig`（apiVersion/enabled/modules）、`XposedModuleConfig`、`XposedScope`（包名+进程名两维匹配，`*`/`com.x.*`/`:remote` 三种写法）、`XposedConfigParser`（**单条容错**：坏条目跳过，只有 JSON 语法错或 `apiVersion != 1` 才整体停用；文件不存在 = `empty()`，永不抛）。③ 加载层 `loader/`：`XposedModuleLoader` 读 `assets/xposed_init` → 解 `lib/arm64-v8a/*.so` 到 `cache/xposed/lib/<id>` 并 chmod → `DexClassLoader(parent=XposedBridge 的加载器，保证 parent-first)` → 按接口分组实例化；`XposedModuleRegistry` 进程内只增不减。④ hook 层 `hook/XposedHookEngine`：**全项目唯一 import lsplant 的地方**（DEVELOPER.md 禁令的例外），维护 `Member → 回调链`（LSPlant 对同一 Member 只能 hook 一次），priority 降序执行、快照发布不持锁。⑤ 模块侧 ABI `de.robv.android.xposed.*`：`XposedBridge`（hookMethod/hookAllMethods/hookAllConstructors/log）、`XC_MethodHook`（+`MethodHookParam`、`Unhook`）、`XC_MethodReplacement`、`XposedHelpers`（反射工具子集）、`XSharedPreferences`（按文件路径直读，无 root 通道）、三个入口接口 + `XC_LoadPackage`。⑥ 调用点只有 `BClient.handleBindApplication` 一处（`makeApplication` 之前，`VMCore.load()` 之后），删掉 `AppInstrumentation.newApplication` 里历史上「曾在这里 loadXposed」的注释并写明原因。⑦ `gradle/consumer-rules.pro` 加 `-keep de.robv.android.xposed.**` / `xin.micro.blackbox.xposed.**`（模块 ABI 被外部写死，混淆即全废）。⑧ 文档：`Bcore/box-xposed/README.md`（目录/config schema/scope 语义/模块要求/与真实 Xposed 差异表/排错）、`Bcore/module.md` 分层图、本文件 §1 表 + 依赖图 + 新增 §3.7。**与真实 Xposed 的差异**：无 zygote —— `handleLoadPackage`/`initZygote` 都是**每进程一次**；资源替换未实现（`IXposedHookInitPackageResources` 只编译兼容）；模块回调异常被吞并记日志（before 出错按默认返回值短路）。**验证**：`javac --release 21` 对 box-xposed 全部 22 个源文件通过（`-Xlint:all` 零警告），`BClient` / `AppInstrumentation` 对 box-client 依赖树通过。按 AGENTS.md 未编译/未运行/未测试。 |
| 0.8.21+ | 待提交 | **perf: 解开 `BProcessManager` 自锁 —— 访客冷启动省掉 3 秒空等**。现象（日志）：`:p0` 启动后 `link-sock: request 1 to pid 15020 timed out`（800ms）→ `link: clientconfig not received within 3000 ms (vpid=0)` → `Binder transaction to IContentProvider code 21 took 3013ms` → `Long monitor contention ... startProcessIfNeedLocked(BProcessManager.java:112) ... for 3.012s`，锁一放开注册立刻成功。**根因**：`startProcessIfNeedLocked` 在持有 `mProcessLock` 时调 `initProcessL`（同步 `ProviderCall` 到访客 stub provider），访客 `BClient.initProcess → VMCore.setVPID → native link 注册 → LinkManager.resolveByVpid → findProcessByVpid` 要的正是同一把锁 → 自锁，只有 native 的 800ms 请求超时才能解开。**改**：① 锁内只做登记（`newRecordLocked` / `findByVpidLocked`），`initLock.block()` 与 `initProcessL` 移到锁外；等待方醒来发现 `client == null` 即重新进入接管。② `ProcessRecord` 新增 `volatile boolean initializing`，只有它为 true 才值得等 `initLock`；陈旧记录（登记了但没人唤醒）直接接管并 `open()` 旧闸门放行等待者。③ 失败路径 `rollback()` 补上 `initLock.open()`（历史上根本没 open，`initProcessL` 抛异常时调用者永久阻塞），`initProcessL` 的异常在调用处 `catch (Throwable)`。④ `onProcessDie` / `killAllByPackageName` / `killPackageAsUser` 的 `record.kill()` 移到锁外（后两个的注释早就写「放锁外做」，代码却在锁内）。⑤ `vpid >= 0` 路径也复用已有记录（原实现每次都新登记，同一槽位可能出现两条 Record）。⑥ `:pN` 的 pid 由 `StubContentProvider` 在回包里自报（`_VM_|_client_pid_`），`getRunningAppProcesses()` 只作回退。⑦ native `link_socket.cpp` 的注册失败退避从固定 `usleep(2000ms)` 改为 200ms 起指数退避（上限 2s），成功后再归零 —— 原来一次退避就吃掉 preload 3000ms 预算的大半，且每次重连前的 `backoff_ms = 200` 会让退避退化。细节见 §5.5-15。按 AGENTS.md 未编译/未运行/未测试。 |
| 0.8.21+ | 待提交 | **feat: link 提升为必须组件 + 只传 vpid 的引导协议（docs/new-native.md 任务）**。需求：① link 在 native 提升为「必须组件、优先加载」；② `io/exec_env.cpp` 构造 LD_PRELOAD 不再传一堆环境变量、只传一个 vpid；③ PRELOAD 正式开始直接向 service 注册并传 vpid、service 按 vpid 发放 clientconfig；④ 拿到 clientconfig 后才继续 PRELOAD；⑤ vmcore 增 `setVPID`、删 `setHostPackageName`/`setExternalDirectoryPrefix`/`setInternalDirectoryPrefix`（连带 setUserId）。**改**：新增 `box-native/src/main/jni/vm_vpid.h`（`box::kVpidEnvName="BOX_VPID"` / `kVpidUnknown=-1`）。① `preload.cpp`：`register_module("link",...,0)` 提到最前（原 500 最后）；安全依据 —— `set_maps_line_filter`/`set_extra_disguise_matcher` 只是写原子槽，hide 后装 read hook 不会覆盖；`is_enabled()` 改判 `BOX_VPID`（`strtol>=0`）。② `io/redirect.{h,cpp}`：`RedirectSnapshot` 增 `int vpid`；新增 `set_vpid(int)`/`redirect_vpid()`，`publish_snapshot_locked` 填 vpid。③ `io/exec_env.{h,cpp}`：删 `syscall_hook_env`/`BOX_VM_PRELOAD`/`BOX_HIDE_FEATURES`/4 个 `BOX_IO_*`，只 push 一条 `BOX_VPID=<vpid>`（取自 `redirect_snapshot()->vpid`）；`kInjectedEnvEntries` 10→4、EnvScratch 删 5 个旧 entry 缓冲加 `box_vpid_entry[64]`。`io/hooks_exec.cpp` 同步删 `ExecState.syscall_hook_env` 与 `BOX_VM_ALL_EXEC_MEM_SYSCALL_HOOK` 透传、`ExecEnvRequest` 字段。④ `io/io_install.cpp preload_init()` 不再读任何 `BOX_IO_*`（配置由 link 提前注入快照），仅 `init_file_redirect_hooks()`。⑤ `link/link_protocol.h`：`kProtocolVersion` 1→2；`kSockRegister` 线格式改为 `in: i32 version, i32 vpid` / `out: i32 result, ClientInfo, i32 hasHidden, RemoteConfig, [hidden]`。⑥ `link_socket.{h,cpp}`：`Registered` 回调签名加 `const ClientInfo&`；`ClientState` 加 `first_config_ready`；新增 `client_wait_for_first_config(timeout_ms)`（`cv.wait_for`），`client_loop` 在 `on_registered` 后置位并 notify，fork 两处重建状态都清 `first_config_ready`；`client_register` 发 `(version,vpid)`、读 `(result,ClientInfo,hasHidden,RemoteConfig,hidden)`；`merge_identity` 允许 `vpid>=0`（0 是合法槽位）；被拒判断从 `seed.processName` 改 `seed.vpid>=0`。⑦ `link_client.cpp`：`on_registered(info,config,hidden)` 回填完整身份+`set_vpid`；`preload_init()` 读 `BOX_VPID`→`client_start`→`client_wait_for_first_config(3000ms)` 阻塞（超时只 `LOGW` 降级、不永久卡）；vpid 未知（ART 首轮 `initPreload`）只 `prepare_state` 不注册；新增 `set_vpid(int32_t,bool)` 供 JNI 调；删 `BOX_LINK_HIDDEN`/`BOX_LINK_IDENTITY` 两个兼容层函数。⑧ service 侧：`link_service.h` 加 `VpidResolver = bool(*)(int32_t vpid, ClientInfo*, RemoteConfig*)` + `service_set_vpid_resolver`；`link_service.cpp`：`State.vpid_resolver`、`resolve_client_by_vpid`（锁外回调 Java）、`handle_register` 读 `(version,vpid)` 校验版本、优先按 vpid 解析否则回退 pid 三级解析、回包带 `ClientInfo`。⑨ `bmlink.cpp`：`JavaBridge.resolve_by_vpid` + `java_resolve_by_vpid`（调 `LinkNative.resolveByVpid(int)`，返回 8 段 `{vuid,userId,baseVUid,packageName,processName,internalPrefix,externalPrefix,hostPackage}`），`nInstallResolvers` 取该 methodID（缺失只 `LOGW` 降级、不 return false）并 `service_set_vpid_resolver`。⑩ Java：`BProcessManager.findProcessByVpid(int)`；`LinkManager.resolveByVpid(int)` 按 vpid 查 ProcessRecord 拼 8 段；`LinkNative.resolveByVpid(int)` @Keep 转发。⑪ VMCore：`VMCore.java` 增 `native setVPID(int)`、删 4 个 setter（`setUserId`/3 个 prefix）；`load()` 仍调 `initPreload()`（此时 vpid 未知，只装 hook 不注册）；`vmcore.cpp` 删对应 4 个 JNI、加 `Java_..._setVPID` → `box::link::set_vpid(vpid,true)`；`BClient.initProcess` 用 `VMCore.setVPID(clientConfig.vpid)` 取代 4 个 setter。⑫ **DEVELOPER.md 同步**：`PathRedirect.java`（`redirect.cpp` 的 Java 版）同构加 `sVpid`/`Snapshot.vpid`/`setVpid(int)`/`vpid()`（默认 -1，不参与路径映射），`BClient.initProcess` 在 `PathRedirect.configure` 前调 `PathRedirect.setVpid(clientConfig.vpid)`；`configure(int,String,String,String)` 签名保持不变。⑬ 文档：`docs/link.md`（概述/架构图 priority/协议表/身份解析零级/preload 顺序/exec 子孙/运行时配置节）与 `AGENTS_MEMORY.md` §4.1/§4.8 同步。**时序**：exec 纯 native 子进程=constructor 读 BOX_VPID→link(0) 阻塞注册拿 config→再 hide/io/syscall；ART `:pN`=`VMCore.load()` 先装 hook（vpid 未知不阻塞）→`BClient.initProcess`→`setVPID` 触发注册+阻塞等 config→`initIORedirect`（idempotent）→配置经快照对已装 hook 生效。**验证**：NDK clang++ `-fsyntax-only` 对 9 个改动 TU 全通过；javac 对 VMCore.java 通过；Java 全量编译因缺 AIDL 生成物/R 类无法在本地做（与改动无关）。按 AGENTS.md 未编译/未运行/未测试。 |
| 0.8.21+ | 待提交 | **fix: hide 模块破坏性过强 —— 抽策略层 + 三项危险隐藏默认关闭 + 视图自检自动降级**。现象：启用 native hide 后 GameGuardian 扫不到 A（匿名）内存，`preload.cpp` 里 `register_module("hide", ...)` 一直挂着 `//会有严重问题`。根因是 hide 无条件改写**所有工具共用的 maps 视图**：① `map_hider` 做相邻 VMA 合并（改分区拓扑）；② `handle_line` 丢弃被隐藏行时没有 `flush_pending`，pending 拖到后面才 flush，输出顺序与内核不一致（**更正旧记录**：`can_merge` 要求 `next.start==previous.end`，跨空洞合并本来就不可能，真问题是顺序）；③ `memory_hider` 把 7 个注入库的文件后备段换成匿名页（扫描器看到凭空多出的 A 区间，且与 link_map 记账脱钩，实测长期 `replaced 0`）；④ `phdr_hider` 整条删 `libvat_native.so` 记录。**改**：新增 `hide/hide_policy.{h,cpp}` —— 8 位掩码策略层（`kHideMapsFilter` / `kHideMapsMerge` / `kHideMapsCrossProcess` / `kHideMemoryReplace` / `kHideProbeModule` / `kHideModuleDisguise` / `kHideFakeProp` / `kHideFakeBuild`），`kDefaultHideFeatures` 只留 filter + disguise + fake-prop + fake-build（跨进程 maps 默认也不碰），`normalize()` 保证「无 filter 则无 merge/mem-replace」「开 merge 必带 cross-process」；`BOX_HIDE_PROFILE` / `BOX_HIDE_FEATURES` / `BOX_HIDE_OFF` / `BOX_HIDE_ON` 四个环境变量，`io/exec_env.cpp` 下发 `BOX_HIDE_FEATURES=<掩码>` 让策略沿 exec 链继承（`kInjectedEnvEntries` 8→10、新增 `EnvScratch::box_hide_entry[64]`、envp 过滤加 `BOX_HIDE_` 前缀）；`VMCore.setHideFeatures(int)` / `getHideFeatures()` 提供运行期开关（注入的 hook 不卸载，只停止改写）。`map_hider.cpp`：`handle_line` 丢弃行前 `flush_pending`，并新增 `MapsStream::pending_raw` + `flush_pending_verbatim()` / `flush_pending_by_policy()` / `drop_pending()` 处理「合并开着时压下的 pending 在策略关掉后仍会被拼成假区间」；合并受 `kHideMapsMerge` 门控、关闭时跳过解析；非 self 的 `/proc/<pid>/maps` 受 `kHideMapsCrossProcess` 门控；`passthrough_read` 快路径（无过滤器+无合并+该 fd 无状态时不分类）；`handle_line_guarded` 的 try/catch + `MapsStream::broken` 降级，转换失败就把原始字节原样交回（**fail-open**：宁可漏隐藏也不能少字节）；`hooked_read` 里“读内核期间 fd 被回收”的分支原本 `return 0`（等于吞掉刚读到的 chunk 并冒充 EOF，扫描器会把只读了一半的 maps 当完整文件）改为把 chunk 原样交出；`g_enabled == false` 时新增 `drain_or_passthrough()`，先 `collapse_output()` 把该 fd 欠的 `out`/`raw` 字节退回原文交完再清槽，避免“关掉的那一瞬间丢一段”。新增 `verify_map_view()` 自检：原始/hook/原始三份快照，要求 hook 视图里每个 `start-end` token 在两份原始快照里出现过（用两份是因为 maps 是活视图，避免把新加载模块误判成伪造区间），不一致就 `LOGE` 返回 false；`link_hidden::set_hidden_libraries` 与 `VMCore.setHideFeatures` 两处调用，失败即 `set_map_hider_enabled(false)`。`phdr_hider.cpp` 与 `fake_build.cpp` 的改写分别受 `kHideProbeModule` / `kHideModuleDisguise` / `kHideFakeBuild` 门控。`hide_init.cpp` 重写为按策略逐项安装并 `LOGI` 说明跳过原因，删掉原 `/* */` 里 11-07 13:21 的 `replaced 0` 历史日志。不动 `can_merge` / 行过滤器语义 / read 热路径锁序（ART CMC GC 的 userfaultfd 锁序反转会 SIGBUS）。**默认行为变化**：merge / mem-replace / probe / cross-process 关；`BOX_HIDE_PROFILE=full` 恢复旧行为。 |
| 0.8.21+ | 待提交 | **refactor: native link 按工作范围拆分目录 —— service 侧移出 box-native**。用户要求「把 box-native 中属于 service 的部分移动到 Bcore/src/main/jni，方便区分代码的工作范围而不是混合在一起」。**改**：`link_service.{h,cpp}` 与 `link_ancestry.{h,cpp}` 从 `Bcore/box-native/src/main/jni/link/` `git mv` 到 `Bcore/src/main/jni/link/`（前者本来就只编进 `libbmlink.so`，后者全仓唯一调用方是 `link_service.cpp` 的 `resolve_client`，客户端零使用）；两端共用的 `link_protocol.h` / `link_wire.h` / `link_socket.*` / `link_shm.*` / `link_registry.*` 与访客专属的 `link_client.*` / `link_hidden.*` 留在 box-native。`Bcore/src/main/jni/CMakeLists.txt`：源码清单改为本地 `link/link_service.cpp` + `link/link_ancestry.cpp` + 3 个 `${BOX_NATIVE_JNI_DIR}/link/*.cpp`，`target_include_directories` 从 1 个根扩到 3 个（`${CMAKE_CURRENT_SOURCE_DIR}` / `${BOX_NATIVE_JNI_DIR}/link` / `${BOX_NATIVE_JNI_DIR}`，分别解析 `link/link_service.h`、共用头裸名、`log.h`）；`bmlink.cpp` 的 `"link/link_protocol.h"` / `"link/link_registry.h"` 改为裸名。`Bcore/box-native/src/main/jni/CMakeLists.txt` 的 `BOX_LINK_SOURCES` 删 `link/link_ancestry.cpp`（客户端不再编这段死代码）。同步 `Bcore/build.gradle`、`bmlink.cpp`、`link_socket.cpp` / `link_client.cpp` 注释、`docs/link.md`（模块划分拆成两表 + 相关文件 + 三处路径引用）、§1 路径表、§4.7 构建说明、§5 新增第 14 条目录约定风险。**没动协议与任何逻辑**，不编译验证（AGENTS.md 要求只交付代码）。 |
| 0.8.12-W | 待提交 | **fix: `getPackageInfo` 跨 binder 崩 NPE（Minecraft PE 等访客启动即死）**。现象：`com.mojang.minecraftpe` 在 `MainActivity.setupCrashHunter → NTCrashHunterKit.init → CUtil.getVersionName` 调 `getPackageInfo` 时收到 `NullPointerException: Attempt to invoke virtual method 'void android.content.pm.ApplicationInfo.writeToParcel(...)' on a null object reference`，栈顶是 `Parcel.createExceptionOrNull`，且**调用链里没有任何服务端帧**（说明 NPE 是在服务端序列化 reply 时抛出、被 `Binder.execTransact` 转成错误码，客户端 `readException()` 再构造同名异常）。**根因**：`0.7.14`（`c4deefd`）为绕开 1MB binder 限制新增的 `PackageManagerCompat.stripComponentApplicationInfo()` 把 activities/receivers/services 的 `applicationInfo` 置 null，而 AOSP `ComponentInfo.writeToParcel` 第一句就是 `applicationInfo.writeToParcel(dest, flags)`，**android-5.1.1 ~ android-37.0 全版本都不判空**（逐 tag 核对过源码）→ 只要 flag 带 `GET_ACTIVITIES`/`GET_RECEIVERS`/`GET_SERVICES` 就必崩；`getInstalledPackages` 因为内部复用 `getPackageInfo` 也一起中招。**改**：① `stripComponentApplicationInfo` → `shareComponentApplicationInfo`，所有组件的 `applicationInfo` 指向 `PackageInfo.applicationInfo` **同一实例**；Android 11(API 30)+ 的 `ApplicationInfo.writeToParcel` 首行 `dest.maybeWriteSquashed(this)`（`PackageInfo.writeToParcel` 开头 `allowSquashing()`、结尾 `restoreAllowSquashing()`）会把重复实例压成「首份全写 + 后续 4 字节回指」，2098 个 activity 的体积回到 1 份；API 23~29 无 squash，退化为整份写，与 AOSP 原生 `PackageParser.generateActivityInfo`（同样是每组件一份）一致，仍不崩。**必须是同一实例**：`maybeWriteSquashed` 走 `ArrayMap<Parcelable,Integer>` 身份比较，`ApplicationInfo`/`ComponentInfo`/`PackageItemInfo` 都没重写 `equals/hashCode`，`new ApplicationInfo(...)` 出来的副本不会被去重。② `generateActivityInfo`/`generateServiceInfo`/`generateProviderInfo` 改用新增的 `generateComponentApplicationInfo()`，在 `generateApplicationInfo()` 返回 null 时用 `fallbackApplicationInfo()`（`new ApplicationInfo()` + packageName/sourceDir/publicSourceDir + `Process.myUid()`）兜底，**组件级永不返回 null**；`generatePackageInfo` 里 `pi.applicationInfo` 走同一个兜底（`PackageInfo.writeToParcel` 允许 null 写 0，但客户端要靠它补组件，别留空）。③ `generateApplicationInfo()` 去掉「host `getApplicationInfo` 抛异常就 `return null`」，改 `catch (Throwable)` 记日志 + `ai.uid = baseApplication != null ? baseApplication.uid : Process.myUid()`，L 的 `scanPublicSourceDir`/`scanSourceDir` 仅在 `baseApplication != null` 时复制；`getPackageArchiveInfo()` 结果判空（apk 被删时它会返回 null）。④ `checkUseInstalledOrHidden()` 容忍 `appInfo == null`（原来 `appInfo.packageName` 直接 NPE）。⑤ `generatePackageInfo` 的 activities/receivers/services 循环改为**过滤 null**后再 `trimToSize`（原来 `num` 恒等于 N，数组里会留空洞，`PackageInfo.writeToParcel` 遇到 null 元素写 0、客户端拿到 null 组件）。⑥ 客户端 `BPackageManager.restoreComponentApplicationInfo` 由「每组件 `new ApplicationInfo(...)`」改成共享同一实例，并给 int 版 `getPackageInfo(String,int,int)` 与两个 `getInstalledPackages` 补上 restore（原来只有 long 版做）。⑦ `LitePackageManagerStub` 的 11 个查询 hook（getPackageInfo/getApplicationInfo/getActivityInfo/getServiceInfo/getReceiverInfo/getProviderInfo/resolveIntent/resolveContentProvider/getInstalledApplications/getInstalledPackages/queryContentProviders）统一包进 `queryFailOpen(...)`：`catch (Throwable)` → `Log.w(TAG, ...)` → 返回 null，让 hook 退化成纯转发，避免服务端任何异常直接打死访客进程。细节见 §5.5-13 |
| 0.8.12-W | 待提交 | **fix: crc 对 `libvat_native.so` 的 libc 完整性检测漏拦 —— 改用「加载时同步插桩」**。现象：检测报 13 项「可执行段被改写」（libc base 0x7d414a4000，偏移 0x75000…0xd5000，涉及 access/chmod/opendir/stat/fopen/execve/chroot/read/pread 等），即 crc 完全没挡住。**归因**：13 项里**没有一项**是「libc 磁盘读取身份不一致」——若 gate 真把 `openReadonlyRaw()` 那次 `openat2` 换成了镜像，检测方随后 `newfstatat(fd,"",AT_EMPTY_PATH)` 与 `newfstatat(path)` 的 st_dev/st_ino 必然不等，必报该条。没报 → **gate 从未拦到那次 openat2** → 检测方读到真实 `libc.so`，活内存里所有 inline 补丁全部暴露。根因是时序：检测方 mmap 匿名页写 `orr x8,xzr,x6; svc #0; ret`、mprotect 成 r-x，然后用它发 openat2；crc 只有「后台线程轮询 maps」这条异步路径（原最早 50ms 一轮），而跳板从 mprotect 到首次调用只隔几十条指令，轮询赢不了 —— 必须改成同步路径。**改**：① `syscall/syscall_hook.{h,cpp}` 新增 `register_library_load_observer`（`kMaxLibraryLoadObservers=4`，表项+release 计数发布），在 `on_load_return` 里于 `scan_after_load` **之前**同步分发 —— 此刻 linker 已完整发布该 so、调用方才刚拿到句柄（Android 在 dlopen 内部已跑完 constructor，所以挡的是「拿到句柄后的第一件事」，对 JNI 库即 JNI 注册 + 那次 Java→native 调用）。② `crc/crc_svcbridge.cpp` 注册 `on_library_loaded`：`is_app_so_path` → 抽出 `instrument_library()`（先 `add_image_module` 进镜像，再 `scan_exec_ranges` 装 mprotect/openat/openat2/newfstatat/fstat/statx 站点）→ `sweep_anonymous_stubs()`；`instrument_probe_modules()` 复用同一函数；`install_svc_bridge()` 末尾先对已加载库同步跑一次。③ 并发：`g_scanned_libraries`/`g_sites_instrumented`/`g_patched_sites` 现在被巡检线程与 dlopen 返回点线程共用，加 `std::recursive_mutex g_instrument_mutex`。④ 巡检节奏 50ms/200ms/1s → 5ms(前3s)/20ms(到30s)/100ms(到2min)/1s，且本轮扫到新库立即 `sweep_anonymous_stubs()`。⑤ `crc/crc_memread.cpp` 的 `install_memory_hooks()` 在**所有模块都有镜像容器**时直接返回：`sanitize_memory` 本来就会跳过这些模块，那套 libc inline hook 对结果零影响，却正是 0xd5000 段 `read/pread/preadv/readv` 的补丁来源；`crc_init.cpp` 因此把 `prepare_image_files()` 提到它之前。细节见 §4.6/§5.5-3 |
| 0.8.12-W | 待提交 | **feat: native link —— 宿主的 native 注册表 + 双向 native 调用通道（socket 控制面 + 共享内存数据面）**。动机：`vmpreload` 会被 LD_PRELOAD 进 vapp **及其所有子进程**，其中绝大多数没有 ART（`ProcessBuilder` 起的 `ls -la /` 就是），以前只能靠 `BOX_IO_*` 环境变量传参，且宿主没有任何手段反向指挥它们。**改**：① 访客侧 `Bcore/box-native/src/main/jni/link/`（编进 `libvmpreload.so`）——`link_protocol.h`（事务码、`ClientInfo`/`RemoteConfig`、上限常量）、`link_wire.h`（socket 用的字节流编解码，**不用 Parcel**）、`link_socket.*`（AF_UNIX/`SOCK_SEQPACKET` 抽象命名空间 `\0blackbox.link.<uid>`，地址只由 `getuid()` 推导，`SCM_RIGHTS` 传 fd，引用计数的 `Connection`，`pthread_atfork` 重建客户端状态）、`link_shm.*`（共享内存环 + `memfd_create`/ashmem 兜底，`__atomic` 同步）、`link_ancestry.*`（`/proc/<pid>/stat` 的 ppid 链归属）、`link_registry.*`（functionId → handler 的函数表，**锁外调 handler**）、`link_hidden.*`（运行期隐藏名单，接 `map_hider` 的行过滤器与 `phdr_hider` 新增的 `set_extra_disguise_matcher`）、`link_client.*`（客户端：注册、配置应用、区域收发、自杀线程）。② 宿主侧 `Bcore/src/main/jni/`（新 `externalNativeBuild`，产物 `libbmlink.so`）——`bmlink.cpp`（JNI 入口全部 `n` 前缀，`@Keep` 的 `resolveClient`/`resolveConfig` 反调）+ `link_service.cpp`（socket 服务端注册表 + Java 解析器 + 广播/自杀/反向调用）。`Bcore/build.gradle` 新增 `externalNativeBuild` 块与 `-DANDROID_STL=c++_shared`。③ **为什么没有 binder**：native 当服务端要的第一个 `AIBinder*` 只能来自 `AIBinder_fromJavaBinder`（要 ART）或 servicemanager 注册（要应用域没有的 SELinux 权限），binder 句柄不能经 `SCM_RIGHTS` 传，fork 继承的 `/dev/binder` 因 `binder_proc` per-open 不可复用。④ **身份与配置上移到宿主**：服务端 `SO_PEERCRED` 拿 pid → `ClientResolver`（`BProcessManager.findProcessByPid`）→ 拿不到再沿 ppid 链找已注册祖先；`RemoteConfig` 由 `ConfigResolver`（`BEnvironmentX` + `ProcessCore`）当场算。访客侧**零 Java 代码**、零必需环境变量（`BOX_LINK_HIDDEN` / `BOX_LINK_IDENTITY` 降级为兼容层）。⑤ Java：`server/{LinkNative,LinkManager,ILinkManager.aidl,BLinkManagerService}`、`ServicesNames.LINK_MANAGER="link_manager"`；app 新增主菜单「已注册进程」（`LinkProcessActivity` + `LinkRepository` + `LinkProcess`）查看注册表并远程自杀。⑥ `gradle/consumer-rules.pro` 补 keep（`LinkNative`/`LinkManager`/`BLinkManagerService`/`ILinkManager$Stub`）。**关键坑（都写进 §4.7 与代码注释）**：a) **绝不能在 socket 连接的读线程里对同一条连接发同步请求**，配置与隐藏名单必须随注册回包一起返回；b) 客户端读线程必须早于注册请求启动；c) 加锁顺序 `mutex → region_mutex`，会回调 Java 的函数必须在锁外；d) `Connection` 必须引用计数，不能 `unique_ptr`；e) `bmlink` 加 `-Wl,-Bsymbolic` 防止与 `vmpreload` 的同名符号串味；f) 容器一律 heap-new 不析构
| 0.8.12-W | 待提交 | **fix: link 注册表覆盖 fork 子进程与 vapp 的 exec 子孙**。现象：真机 `ps` 里有 10 个同 uid 进程，「已注册进程」只显示 4 个。两个互不相同的根因：① **fork 子进程永远注册不上** —— fork 只复制调用线程，`link` 的后台连接线程在子进程里不存在，但 `ClientState::thread_started` 是普通 `bool`（被继承成 `true`），子进程再调 `client_start()` 直接 `return true` 永不建线程；同理 `link_client.cpp` 的 `State` 里指向前一进程的共享区域与连接也被继承。② **vapp exec 出的系统程序完全没注入** —— `hooked_execve` 只按路径判断 `inject_guest = program_is_guest || interpreter_is_guest`，而 vapp 由 zygote fork 出来、环境里没有 `LD_PRELOAD`（`libvmpreload.so` 靠 `System.loadLibrary` 的 `DT_NEEDED` 进入），它 exec 的 `sh`/`logcat`/`grep` 都在 `/system/bin` 下，(a) 判定不成立 → 拿不到 shim、既不重定向也不注册。**改**：① `link_socket.cpp` 加 `pthread_atfork(nullptr, nullptr, on_fork_child)` 的 child handler（换新 `ClientState`、`seed.pid = getpid()`、`forked = true` 让连接线程先 `usleep(150ms)` 等 fork+exec 走完、继承的 fd 直接 close），并给 `client_state()` 加按 `getpid()` 的惰性兜底；`link_client.cpp` 的 `state()` 同样按 pid 重建（只保留 `info`/`config`/`hidden_count`，丢弃承接来的共享区域）。**这两处都绝不能 lock 旧状态的互斥锁** —— 旧锁可能正被已消失的线程持有。② `hooks_exec.cpp` 的 `inject_guest` 追加 `|| virtual_process`（`redirect_snapshot()->internal_prefix[0] != '\0'`），虚拟进程的子孙一律继承 `BOX_IO_*` 与 `BOX_VM_PRELOAD`，exec 后构造函数重跑模块、由 socket 通道重新注册。详见 §4.7 |
| 0.8.12-W | 待提交 | **fix: Dobby arm64 重定位缺 LDRSW/PRFM/SIMD 字面量支持导致 `assert(0)` 杀掉访客**。现象：`com.netease.mc.m4399`（我的世界 M4399 版）在 `:blackboxa64:p0` 线程 SIGABRT，abort message 为 `Dobby-latest/source/InstructionRelocation/arm64/InstructionRelocationARM64.cc:208: int relo_relocate(relo_ctx_t *, bool): assertion "0" failed`，栈 `relo_relocate ← GenRelocateCode ← GenRelocateCodeAndBranch ← InterceptRouting::GenerateRelocatedCode ← InstructionInstrumentRouting::DispatchRouting ← DobbyInstrument ← libvmpreload.so (search_syscall_buffer / box::syscall_hook::scan_memory_range / scan_exec_ranges)`，即 syscall 模块扫到 `svc` 站点后插桩时崩。根因：`inst_is_ldr_literal` 的判据 `(instr & LoadRegLiteralFixedMask=0x3B000000) == LoadRegLiteralFixed=0x18000000` 只置 bit24/25/27/28/29，**不含 bit26(V) 与 bit30:31(opc)**，7 种字面量编码（`ldr w`=0x18000000 / `ldr x`=0x58000000 / `ldrsw`=0x98000000 / `prfm`=0xD8000000 / `ldr s`=0x1C000000 / `ldr d`=0x5C000000 / `ldr q`=0x9C000000）全部落进同一分支，而分支内只处理 `opc==0b00`(LDR Wt) 与 `opc==0b01`(LDR Xt)，其余命中 `UNIMPLEMENTED()`（= `FATAL` + `assert(0)`）。**改**：① `source/core/arch/arm64/registers-arm64.h` 在 `W()`/`Q()` 之间补 `static constexpr CPURegister S(int)`/`D(int)`（`Assembler::ldr(Register,int64_t)` 的 switch 本就有 `kSIMD_FP_Register_S/D/Q` 三个分支，却只提供 `Q()` 工厂）；② `source/core/assembler/assembler-arm64.h` 在写死 `OP_X(LDR)` 的 `ldr(const CPURegister&, const MemOperand&)` 之后新增 `void load_store(LoadStoreOp, const CPURegister&, const MemOperand&)`（**不叫 `ldr`**，否则与两个既有重载歧义）；③ `InstructionRelocationARM64.cc` 新增 `ldr_literal_load_target()` 按 `V`/`opc` 映射 7 种变体到 `LDR_w`/`LDR_x`/`LDRSW`/`PRFM`/`LDR_s`/`LDR_d`/`LDR_q` + 对应寄存器（V=1&&opc=11 是架构保留编码，返回 false），`inst_is_ldr_literal` 分支统一 `_ Mov(TMP_REG_0, dst_vmaddr); _ load_store(...)`，无法映射时 `ERROR_LOG` + `return -1` 取代 `UNIMPLEMENTED()`；`GenRelocateCode()` 判 `ret != 0 || ctx.relocated == nullptr` 后 `relocated->reset(0, 0)`（后者是 `AssemblyCodeBuilder::FinalizeFromTurboAssembler` 在 `allocateExecBlock` 返空时的路径，早前会裸解引用变 SIGSEGV）。**为什么 PRFM 也要重算地址**：重定位后的指令不在原址，PC 相对偏移已失效，照抄原指令会预取错位置；PRFM 的 Rt 位域放的是 `prfop` 而非寄存器号，而 `LoadStore` 写的正是同一段位域，把 code 原样传入即精确复现。**为什么可以不再 assert**：插桩是「能装就装、装不了就跳过」的尽力而为操作，不能因一条不认识的指令 abort 宿主进程；即便将来再撞未覆盖编码，也只跳过该站点。失败链天然闭合：`reset(0,0)` → `InterceptRouting::GenerateRelocatedCode()` 的 `relocated_->size == 0` 判失败 → `DobbyInstrument` 返 `RS_FAILED` → `instrument_with_checks` 按 `RT_SUCCESS` 以外处理。未改 x86/x64/arm 的 `GenRelocateCode` 签名（各自有独立重试逻辑，对外签名不变，其它架构零影响）。注意 `registers-arm64.h:148-150` 的 `#define W(code) CPURegister::W(code)` 等宏会让 `CPURegister::W(code)` 二次展开，故通用寄存器用宏、SIMD 用限定名。详见 §5.5-12 |
| 0.8.12-W | 待提交 | **feat: 设置中新增「启用性能监测」浮窗（CoreControl 分组）**。新增 `app/src/main/java/xin/micro/blackboxa/util/PerfMonitor.java`：`TYPE_APPLICATION_OVERLAY` 窗口 `Gravity.TOP\|CENTER_HORIZONTAL`、`FLAG_NOT_FOCUSABLE\|FLAG_NOT_TOUCHABLE`、半透明圆角黑底 TextView，文本格式 `[xx%,xx°C]`；采样线程 `HandlerThread("PerfMonitorSampler")` 每 1000ms 一次，UI 回主线程。CPU 占用 **主路径改用 cpuidle**（Android 10+/API29 起 SELinux 对 `untrusted_app` 拒读 `/proc/stat`：`avc: denied { getattr } for path="/proc/stat" tcontext=u:object_r:proc_stat:s0`，连 `getattr` 都不给，Java 侧 `new FileInputStream("/proc/stat")` 直接抛异常 → 旧实现恒返回 -1 显示 `--%`）：枚举 `/sys/devices/system/cpu/cpuN/cpuidle/stateM/time`（实测 app 身份可读，16 个文件全部 OK），按核心把该核所有 state 的累计空闲 µs 求和，`busy = 1 - idle增量/elapsed`，再按 elapsed 加权汇总成全核占用。**关键坑**：sysfs 读一次要几十毫秒（实测 16 文件快照 312ms、8 文件 196ms），若用整轮采样前后的统一时间戳算 elapsed，采样耗时本身会污染 1 秒窗口，空闲时甚至算出 -27% 这类负值；因此 elapsed **必须逐核心单独记录、且时间戳紧贴文件读取**（读前后各取一次 `elapsedRealtimeNanos()` 取中点）。校准结果（1s 窗口，8 核）：空闲 10%、4 核忙 58%、8 核满载 100%，与 `/proc/stat` 对照一致。结果再做 `0.4*旧 + 0.6*新` 平滑；`/proc/stat` 保留为回退路径（老系统/可读环境），两者都失败才显示 `--%`。首次采样无历史样本返回 -1。核心 hotplug 上下线由每 `CPU_IDLE_RESCAN_MS`(5000ms) 无条件重扫路径列表跟进，单核读失败只作废该核历史、不影响其它核心。温度优先枚举 `/sys/class/thermal/thermal_zone*/temp` 且 `type` 命中 `cpu/soc/tsens/ap/big/little/cluster/core/gpu`（命中不到才用未被 `battery/charger/usb/pa_/skin/quiet/wlan/modem/nfc/flash` 排除的候选），取最大值；值 >1000 视为毫摄氏度 /1000；读不到退回 `ACTION_BATTERY_CHANGED` 的 `EXTRA_TEMPERATURE`（1/10 °C）。热区列表空时每 5s 重扫一次（`THERMAL_RESCAN_MS`）。`start()/stop()/isRunning()/canDrawOverlays()` 全部 static synchronized。**权限**：启用前 `Settings.canDrawOverlays()`，缺权限时 `ACTION_MANAGE_OVERLAY_PERMISSION`（`package:` uri）走 `registerForActivityResult` 引导授权，回来复查；`ActivityNotFoundException` 退回 `ACTION_APPLICATION_DETAILS_SETTINGS`。开关 key `perf_monitor`（`PerfMonitor.PREF_KEY`）写进 `<pkg>_preferences`；读取时用 `PerfMonitor.isRunning()` 而非持久化值，避免进程重启后开关与实际状态不一致；`App.onCreate()` 的 `restorePerfMonitor()` 在 `isMainProcess()` 为真且权限仍在时自动恢复，权限被收回则把持久化值改回 false（子进程 `:p0`/`:black` 也会跑 `onCreate`，不加进程判定会叠出多个同位置窗口）。窗口 `params.y = statusBarHeight()`（`getIdentifier(\"status_bar_height\",\"dimen\",\"android\")`，取不到则 0），避免贴在状态栏底下被遮挡。**注意**：`android.permission.SYSTEM_ALERT_WINDOW` 只加在 `app/src/main/AndroidManifest.xml`（Bcore 早有一份，宿主与访客同 uid 共用）。改动文件：`PerfMonitor.java`(新)、`SettingFragment.java`、`App.java`、`res/xml/setting.xml`、`res/values/strings.xml`、`app/src/main/AndroidManifest.xml` |
| 0.8.12-W | 待提交 | **fix: Android 16 通知分组缓存崩溃（`Package com.tencent.tim is not owned by uid <host>`）**。现象：TIM 访客启动即被 `SecurityException` 杀死在 `QQ_COMMON` 线程（`com.tencent.qqnt.notification.logic.NotificationHandler.<init>` → `NotificationManager.getNotificationChannelGroups()`）。根因：Android 16 给 `getNotificationChannelGroups()` 加了 IpcDataCache，缓存查询直接调 AIDL 的 `getNotificationChannelGroupsWithoutChannels(访客包名)`；`NotificationManagerStub` 只 hook 了 `getNotificationChannelGroups`，这个新变体漏网，带访客包名落到真实 NMS → `checkCallerIsSameApp` 抛异常。**改**：① 注册 `GetChannelsHook("getNotificationChannelGroupsWithoutChannels", true)`；`GetChannelsHook` 的 group 判定从「等于 `getNotificationChannelGroups`」改成 `startsWith("getNotificationChannelGroups")`；`...WithoutChannels` 用 `mirror.android.app.NotificationChannelGroup.mChannels` 清空子渠道（客户端会自己按 groupId 挂回来，否则重复）。② 新增 `resolveGuestPackage(Object[])`：服务端存储按<b>访客包名</b>分桶，而 `callingPkg` 参数常是被 `ContextFixer` 改成宿主包名的 `getOpPackageName()`，所以选第一个「已安装的访客包名」，否则退回 `BClient.getVPackageName()`。③ `CreateNotificationChannelsHook` 用新增的 `ParceledListSliceCompat.getList(Object)` 解包（Android 11+ AIDL 传 `ParceledListSlice`，原来的 `instanceof List` 从不命中，渠道创建一直是静默 no-op）。④ 新增 `GetChannelGroupHook`（分组改从服务端存储按 id 查，替换原来的 `ReplaceCallingPkgAndLastUserIdMethodHook`——真实服务里访客分组本就不存在，以前恒返回 null）与 `GetConversationChannelHook`（渠道 id 在 args[3]，不是最后一个 String；服务端 `canNotifyAsPackage` 对访客必抛 `Pkg X cannot read channels for Y`）。⑤ 补齐同一类崩溃入口：`isPackagePaused`/`areBubblesAllowed`/`shouldHideSilentStatusIcons`/`setNotificationDelegate`/`getNotificationDelegate`/`canNotifyAsPackage` 用 `ReplaceCallingPkgMethodHook`，`getBubblePreferenceForPackage` 用 `ReplaceUidAndPackageMethodHook(name,0)` 成对改写包名+uid。⑥ **补齐 @hide 的 `*ForPackage` 全族**（真实服务里是 `checkCallerIsSystem` / `enforceSystemOrSystemUI`，访客一调必抛）：`getNotificationChannelsForPackage`/`getNotificationChannelGroupsForPackage` 走存储；新增 `ChannelByIdHook(name, index, group)` 处理 `getNotificationChannelForPackage`(id 在 args[2])/`getNotificationChannelGroupForPackage`(args[0])/`getPopulatedNotificationChannelGroupForPackage`(args[2])；新增 `CountChannelsHook` 处理四个计数接口（按存储实际数量，boolean 返回类型转成 `count == 0`）；`createNotificationChannelsForPackage`/`updateNotificationChannelForPackage`/`updateNotificationChannelGroupForPackage`/`createConversationNotificationChannelForPackage` 也接了 `CreateNotificationChannelsHook`（同时支持裸对象参数与 `ParceledListSlice`）。⑦ **新增两个通用兜底 hook**：`ReplaceComponentPkgHook(name)`（把参数里的 `ComponentName` 包名换成宿主，用于监听器/条件提供者查询类）与 `FixedResultHook(name, result)`（直接返回类型正确的默认值，用于「只认 system」或「要求 MANAGE_NOTIFICATIONS / MANAGE_NOTIFICATION_LISTENERS / INTERSECT 权限」的接口）。勿扰/自动规则整族（`get/setAutomaticZenRule*`、`setInterruptionFilter`、`setNotificationPolicy`、`setNotificationPolicyAccessGranted`、`setZenMode`、`setManualZenRuleDeviceEffects`、`matchesCallFilter`、`isInCall`、`getZenModeConfig`、`getDefaultZenPolicy`、`notifyConditions`——它换包名也没用，真实服务第一句是 `mConditionProviders.checkServiceToken(provider)`，访客的 token 从未被系统绑定）全部固定返回值，否则 QQ/TIM 在启动路径上探测勿扰策略时会被未捕获的 `SecurityException` 打死。**注意 `addMethodHook` 是 `Map.put`，同名重复注册会静默覆盖**——本次已清掉 `setNotificationPolicy`/`setNotificationPolicyAccessGranted`/`removeAutomaticZenRules`/`addAutomaticZenRule` 四处重复。⑧ 再补一层「启动期探测」兜底：`hasSentValidMsg`/`isInInvalidMsgState`/`hasUserDemotedInvalidMsgApp`/`hasSentValidBubble`/`setInvalidMsgAppDemoted`/`allow|disallowAssistantAdjustment`/`setBubblesAllowed`/`areBubblesEnabled`/`isPermissionFixed`/`setNotificationPolicyAccessGrantedForUser`/`getAllowedNotificationAssistantForUser`/`setNASMigrationDoneAndResetDefault`/`isSystemConditionProviderEnabled`/`cleanUpCallersAfter`/`getEffectsSuppressor`/`unlockNotificationChannel`/`unlockAllNotificationChannels`/`getPackagesBypassingDnd`/`getNotificationHistory`/`notifyConditions`，全部 `FixedResultHook` 给类型正确的默认值（`removeAutomaticZenRules` 是 boolean 不能给 null，否则访客侧拆箱 NPE；集合类给 `emptyParceledListSlice()`）。`NotificationManagerStub` 的 hook 总数从 24 涨到 117。规则见 §3.5 |
| 0.8.12-W | 待提交 | **perf: 构建提速（Gradle 配置 + native PCH）**。基线 `build/reports/profile/profile-2026-11-06-21-30-28.html`：总 2m23s，三块大耗时分别是 `buildCMakeDebug` 44.7s、`DexingWithClasspathTransform` 27.4s、库模块 javac 串行 8.2+11.7+5.9+4.0s，另有 Configure Projects 9.99s。**改**：① `gradle.properties` — `-Xmx2048m` → `-Xmx3072m -XX:MaxMetaspaceSize=768m`（2g 下 dexing 反复 Full GC）、开 `org.gradle.parallel` / `configuration-cache`（`problems=warn`）/ `caching`、**删掉 `configureondemand`**（与配置缓存不兼容且切碎 task graph）。② `settings.gradle` 新增 `dependencyResolutionManagement`（6 个仓库，aliyun 镜像在前，`RepositoriesMode.PREFER_SETTINGS`），root `build.gradle` 的 `allprojects{repositories{}}` 与 `app/build.gradle` 尾部那份**完全重复的第三份**一起删掉；`buildscript{}` 的仓库保留（早于 settings 生效）。③ `build.gradle` 的 `task clean` 改 `tasks.register('clean', Delete) { delete rootProject.layout.buildDirectory }`。④ 关掉无消费者的 buildFeatures：`app` 的 `buildConfig`、`Bcore` 的 `aidl`+`buildConfig`、`box-client` 的 `aidl`（grep 确认全仓库零 `BuildConfig` 引用、这三个模块零 `.aidl`）。⑤ **native PCH**：新增 `Bcore/box-native/src/main/jni/prefix.h`（纯 libc/NDK/STL，**不含项目头**，避免改一个头就整模块重编）与 `prefix_vmcore.h`（多一个 `jni.h`），`CMakeLists.txt` 里 `target_precompile_headers(vmpreload/vmcore)` + **`target_compile_definitions(... _GNU_SOURCE)`**（15 个 TU 自带 `#define _GNU_SOURCE`，命令行不定义的话宏状态与 PCH 不符，clang 会**静默丢弃 PCH**）；Dobby 子目录不加 PCH（`-std=c++11` 且 111 个 TU 多为 arch 空文件）。⑥ `gradle/package-plugin.gradle` 的 `doLast` 不再访问 `project.*`（属配置缓存违规），`buildDir`/`pluginJson` 在配置期取成 local；**`dependsOn` 的 `tasks.named('assembleRelease')` 必须留在 `tasks.register` 的配置闭包里**，提前到闭包外会因 AGP 尚未建任务而报 `Task with name 'assembleRelease' not found`。**明确动不了**：27.4s 的 classpath dexing 是 `minSdk 23 < 24` 强制的、`generateDebugGlobalSynthetics` 因 Java 21 已隐式开启、`dataBindingGenBaseClassesDebug` 是 viewBinding 的 codegen（不是 databinding，六个布局没有一个用 `<layout>` 根标签但也消不掉）。细节与「别再改回去」清单见 §2.2 |
| 0.8.12-W | 待提交 | **refactor: 插件目录重构（`plugins/` + 公共构建脚本 + 插件模板）**。`examplePlugin/` → `plugins/plugin-kirito/`（顺带把 java 包从占位的 `com.example.plugin` 改成 `com.kirito.plugin`，同步 namespace / `boxplugin.json` 的 `mainClass` / JNI 符号 `Java_com_kirito_plugin_Entry_nativeHello` / native 库名 `libkirito.so`；`README.md` 重写为中文并修正仓库内已过期的产物名）、`boxdebug/` → `plugins/plugin-boxdebug/`（**只改构建脚本，包名 `com.boxdebug` 保持不动**，理由见 §5.5-10）；以 kirito 为蓝本重置 `plugins/plugin-example/`（只留 `Entry.java` + 最小 `native-lib.cpp`，`Entry` 把四个 `PluginEvent` 全部打印、native 只回一句 Hello）。**新增 `gradle/plugin-common.gradle`**：插件 `build.gradle` 收敛到 `plugins{}` + `ext.pluginId` + `namespace` + `apply from`，按有无 `src/main/cpp/CMakeLists.txt` 自动决定 native 构建与 `includeNativeLibraries`，统一 `arm64-v8a` / Java 21 / Dobby 开关 / `compileOnly` / `packagingOptions.jniLibs.pickFirsts`，并把 debug 与 release 的 `minifyEnabled` 都钉死 false（按 `mainClass` 字符串反射加载，混淆必炸）。`settings.gradle` 用 `project(':plugin-x').projectDir = new File(settingsDir, 'plugins/plugin-x')` 重定向，**模块路径仍是平铺的 `:plugin-kirito`**，不引入 `:plugins:` 前缀。同步修正的旧说法：`PluginManager.java:77` 的示例名、`DexKitCompat.java` / `box-native/build.gradle` 的注释、`Bcore/module.md` 的模块列表、`doc/plugin_ai.md` 的路径与示例 id |
| 0.8.11 | `cad1ab5` | **chore: 注释压缩 + `InstallResult` 预留字段**。48 个文件几乎全是注释折行/精简（`hook/*`、`io/*`、`view_filter`），逻辑只多了一处：`hook_backend.h` 的 `InstallResult` 加 `duplicate` / `conflict` / `published` 三个字段。**注意这三个字段至今没有生产者** —— 同一处注释声称的去重表 `g_install_records` 在仓库里并不存在（见 §5.2.1），`duplicate`/`conflict` 恒为 false。读 `published` 是安全的（`install()` 里会按实际结果写），前两个别当契约用 |
| 0.8.10 | `6f692e0` | **refactor: hook 后端改为「PLT 优先、inline 只在两处兜底」+ 停用 crc + fix 冷启动 SIGSEGV**。① `hook_config.h` 把 `kInlineFramework` 从 `kShadowhook` 改回 **`kNone`**、`kPltFramework` 改回 `kBytehook`（`kPltScopeAll` 保持 true）——理由写在同一文件的长注释里：io 一张表 ~100 个符号全量 inline 会逐段改写 libc 代码页、吃掉 ShadowHook 每个 ELF 的 island 池，而 PLT 已覆盖「访客 so 经 GOT 调用」的绝大多数场景。② 因此 `io_install.cpp` 里 `getdents64` 与 `execve` 的 `force_inline` 双双改回 **false**（整张 io 表现在一条 force_inline 都没有，进程级调用点只剩 mprotect / `dl_iterate_phdr` / `__loader_dl_iterate_phdr`）。③ `preload.cpp:78` 把 `register_module("crc", ..., 400)` **注释掉**，crc 从此编进库但不初始化。**SIGSEGV 事故与修法**：现象是 `:p0` 在 `handleBindApplication` 后立刻 `SIGSEGV / SEGV_ACCERR`，512 帧全在 `hooked_pread`、`sp` 每帧减 0x50（栈溢出）。根因：旧配置 `kShadowhook`+`kBytehook` 下 `g_inline_patched` 只有 64 槽，io 表 ~100 个符号必溢出；`install_inline()` 又只返回 `bool`，把「库报错」与「同一入口已装过、这次没拿到转发目标」混成 `false`，`install()` 于是认定 `entry_rewritten = false`，PLT 腿照常 `publish(dlsym 入口)` → 替换实现转发即跳回自己。**改**：`hook_backend.h` 新增 `enum class InlineOutcome{kFailed,kInstalled,kAlreadyHooked,kHookedByOther}` + `entry_may_be_rewritten()`；补丁记录换成定长开地址哈希（`kInlinePatchCapacity = 1024`、`kInlineProbeLimit = 64`、`g_inline_record_complete` 单调降级标志）；`shadowhook_install()` 把 `HOOK_DUP`/`DUP`/`HOOK_MULTI_DUP`/`MODE_CONFLICT` 与 `orig_addr == target` 归为 `kHookedByOther`；`dobby_install()` 对 `original == request.target` 回滚并报 `kHookedByOther`；`bytehook_install()` 发布前拒绝 `target == replacement`。**同时** `install()` 从「每符号 inline + PLT 全量叠加」改为 **PLT 优先**（`force_inline` 只走 inline；普通符号只装 PLT，`plt_registered` 为真即返回；PLT 未配置/登记失败才整表回退 inline，`g_plt_fallback_logged` 只打一次）。细节见 `hook/docs.md` §9/§11/§12 |
| 0.8.9 | `cd8d66a` | **fix: libc 权限异常 rwxp（ShadowHook inline 补丁不还原页权限）**。根因：`hook_config.h` 的 inline 腿已切到 ShadowHook 2.0.1，其 arm64 补丁（`sh_inst_safe_rewrite`）把被 hook 函数入口页 mprotect 成 `PROT_READ\|PROT_WRITE\|PROT_EXEC`（rwxp）且**从不还原**；io 模块用它给 libc 的 ~100 个函数（open/stat/fstat/getdents64…）下 inline hook，libc 代码页永久 rwxp → 检测方报「可写可执行」。**不是 Dobby**（Dobby 的 `DobbyCodePatch` 自己恢复 RX），符合用户判断。**改**：`syscall_scan.h/.cpp` 新增 `restore_code_pages_strict()`（与 `restore_code_pages` 的区别——后者只补回「原本含 PROT_WRITE 的页」，本函数无条件对每页 mprotect 回 capture 记录的权限，因为 ShadowHook 把原本 r-x 的普通代码段也留在 rwxp）；`hook_backend.cpp` 的 `install_inline()` 在 kShadowhook 腿补丁前 `capture_code_pages(target,16,pages,2)`、补丁后无论成败 `restore_code_pages_strict()`；`install()` 主流程的 inline 分支拿 `PatchGuard`（capture→补丁→restore 是不可分割的页权限操作，与 DobbyInstrument 串行），但 `install_inline` 自身**不再拿锁**——`install_mprotect_hook()`（`syscall/hooks/mprotect.cpp:150`）在调 `install_hook_slot` 前已持有 PatchGuard，再拿会 std::mutex 二次加锁死锁。**注意**：ShadowHook 的 island（二级跳转）走 `mmap(PROT_READ\|WRITE\|EXEC, MAP_ANON)` 分配为匿名 rwxp，对应「Anonymous executable pages」告警，是独立问题、不在本次修复范围 |
| 0.8.9 | `cd8d66a` | **feat: crc 升级为「磁盘侧为主」，补 fd/路径身份层与运行期模块追加**。原因见 §4.6 开头：旧的双向伪装自相矛盾（内存侧输出 D、磁盘侧输出 P，检测方各读一次就得到 D≠P），且内存侧对「直接解引用 `region.start`」天生无效。**新增** `crc/crc_viewhook.{h,cpp}`（fd/路径身份修正：`fstat`/`fstatat(AT_EMPTY_PATH)`/`statx` 归还真实模块 stat、`readlink` 归还真实模块路径、`stat(镜像路径)` 同上、`getdents64` 藏掉 `.artwork` 与 `.art_cache_*`；两级判定，先比 `size == file_size + kImageSlackBytes` 再裸 `readlinkat` 确认）；`io/view_filter.{h,cpp}`（四个过滤器 `FdStatFilter`/`FdStatxFilter`/`PathViewFilter`/`DirentHideFilter` + `filter_dirent_buffer` 原地压缩 + `kDirentFilterRetries=8`）；`io/hooks_stat.cpp` 新增 `hooked_fstat`，`fstatat`/`statx` 接上视图过滤器；`io/hooks_dir.cpp` 新增 `hooked_getdents64`（`force_inline=true`，libc `readdir` 直接调它）。**改** `crc_image.cpp`：区间表从静态数组改为**三缓冲不可变快照**（`ImageTable`/`g_reader_count[3]`/`TableRead`/`publish_table`，写者挑一块非活动且读者计数为 0 的缓冲写完再切换，抢不到就放弃本次发布），新增 `add_image_module()`（运行期追加模块）、`copy_image_module()`/`copy_image_module_path()`/`copy_image_ranges()`/`image_module_size_matches()`/`image_module_name_matches()`/`image_generation()`；`sanitize_memory` 对容器就绪的模块**不再改写**（判据 `image_container_active()`），并把「读失败清零」改成保留原字节。`crc_snapshot`：`kImageSlackBytes` 提到头文件、`module_index_for_image_path` 接受 `".bin (deleted)"`、`fill_image_locked` 的写入计划按 `image_generation()` 失效。`crc_svcbridge`：插桩 so 后调 `add_image_module`、gate 新增 `__NR_getdents64` 补读循环、观察者改用 `register_module_path()` 线程局部副本。**为什么 `filter_dirent_buffer` 返回 0 不能当 EOF**：某一批可能全被隐藏，直接返回 0 会让应用自己的目录少一截（副作用外泄比不隐藏更容易被发现），两处调用点都是补读循环，用尽才当 EOF |
| 0.8.9 | `23e2ec5` | **feat: 访客内「所有文件访问权限」恒为已授予**（`MANAGE_EXTERNAL_STORAGE`，解决 MT 管理器一类 App 因 `Environment.isExternalStorageManager()` 返回 false 而禁用文件管理功能）。新增 `box-client` 的 `client/utils/AllFilesAccess.java`（op 92 / 权限名字面量 / `isSupported()` 门控 / `SyncNotedAppOp` 反射构造 / `disableFrameworkCaches()`）、`hook/base/AllFilesAccessAppOpHook.java`（按入口返回 int `MODE_ALLOWED`、`SyncNotedAppOp` 或直接吞掉 `finishOperation`）、`hook/base/AllFilesAccessPermissionHook.java`（按权限名放行）。改：`AppOpsManagerStub` 与 `SmtOpsManagerStub` 把原来的 `checkOperation`/`noteOperation`/`startOperation`/`finishOperation` 简单改写升级为上面这套（并补 `*ForDevice`/`*Raw`/`noteProxyOperationWithState`）；`ActivityManagerStub` 加 `checkPermission`/`checkPermissionForDevice`；`PermissionManagerStub` 加 `checkPermission`/`checkUidPermission` 并主动替换 `ActivityThread.sPermissionManager`；`LitePackageManagerStub` 补 `checkPermission`/`checkUidPermission`；`ActivityThread` mirror 新增 `sPermissionManager`；`PermissionCacheCompat` 追加关闭 package-name 与 app-op mode 两份缓存；`PackageManagerCompat` 给该权限的 `requestedPermissionsFlags` 打上 `REQUESTED_PERMISSION_GRANTED`。**为什么必须三处一起改**：见 §5.5-11 |
| 0.8.8 | `9afba2c` | **chore: hook 注释压缩 + 后端默认值试探（已回滚）**。除注释外只有 `hook_config.h` 三行：`kInlineFramework` 由 `kNone` → `kDobby`、`kPltFramework` 由 `kBytehook` → `kNone`、`kPltScopeAll` false → true。也就是短暂尝试过「纯 inline、无 PLT」的配置。**该配置在下一版就被推翻了**（`23e2ec5` 换 ShadowHook，`6f692e0` 回到 `kNone`+`kBytehook`），现在的值见 §4.2.1。读老日志时如果看到「没有 PLT 相关输出」，先确认当时是不是这个 commit |
| 0.8.7 | `f87b56b` | **split hook framework：hook 后端拆成三个独立实现 + 引入 ByteHook（PLT/GOT）/ ShadowHook（inline）**：`hook/` 新增 `hook_backend.{h,cpp}`（分发器）、`dobby/dobby_backend.{h,cpp}`（原 `hook_slot.h` 里的 inline 机制搬出）、`shadowhook/shadowhook_backend.{h,cpp}`（`shadowhook_init(MULTI)` + `shadowhook_hook_func_addr_2`，代理链为空时回滚）、`bytehook/bytehook_backend.{h,cpp}`（`shadowhook_prepare()` + `bytehook_init(MANUAL)` + `bytehook_hook_partial` 长期任务，对每个新加载的访客 so 改 GOT 槽）、`self_libraries.h`（注入库名单唯一来源）。**配置改为「两个独立槽位各选一个实现」**：`hook/hook_config.h` 的 `config::kInlineFramework`（`kNone`/`kDobby`/`kShadowhook`，**单选**——两个 inline 框架都在改同一函数入口，不能并存）与 `config::kPltFramework`（`kNone`/`kBytehook`），另有 `kPltScopeAll`；默认 `kNone` + `kBytehook`，与拆分前行为等价。**没有** Gradle 属性 / CMake 缓存变量，三个库无条件编译链接。（中间草稿里曾出现 `kEnableInlineHook`/`kEnablePltHook` 两个 bool，已废弃。）`HookSlot` 改单原子 CAS（消掉「已发布但指针为空」窗口）。`HookSpec`/`Installer` 增加 `force_inline`，execve / mprotect / `__loader_dl_iterate_phdr` 三处强制走 inline；inline 槽位为 `kNone` 时 `force_inline_framework()` 退回 Dobby，不静默跳过。PLT 腿的替换实现**不使用** `BYTEHOOK_CALL_PREV`（AUTOMATIC 帧栈模型与本项目不兼容），原始实现取 dlsym 结果发布；inline 腿已改写入口时清空 `publish` 防无限递归，但**仍然装 PLT**（别名对应不同 GOT 槽）。联动改动：`exec_shim.cpp` 的 `kShimLibraries`、`hide_init.cpp` 的 `kHiddenLibraries` 加 libbytehook/libshadowhook；`syscall_scan.cpp` 的 `is_injected_library_name` 与 `phdr_hider.cpp` 的 `needs_disguise` 改为复用 `is_self_library`。详见 §4.2.1 |
| 0.8.6-W | `b97b8c0` | **首次引入 bytehook / dobby / shadowhook 后端（初版，`0.8.7` 完成拆分）+ io/ 诊断开关 + exec 原子性修复**：`hook/` 新增 `bytehook_backend.{h,cpp}`、`dobby_backend.{h,cpp}`、`hook_backend.{h,cpp}`（初版分发器）、`self_libraries.h`（注入库名单唯一来源）；`hook_config.h` 初版为 `kEnableInlineHook`/`kEnablePltHook` 两个 bool（`0.8.7` 改成单选枚举）；`HookSlot` 改单原子 CAS；`HookSpec`/`Installer` 增加 `force_inline`。io/ 新增 `io/path_trace.{h,cpp}`（`BOX_IO_PATH_TRACE=1` 记录每次映射决策到 `<internal_prefix>/path_trace.log`，关闭时只有一次原子读；`.bss` 缓冲 + `g_scratch_busy` 单飞 + 保存/恢复 errno）；`io_install.cpp` 新增 `BOX_IO_HOOKS_OFF=a,b,c`，安装时跳过指定符号（不重编就能二分是哪个 hook 引起崩溃）。**修回 `hooks_exec.cpp` 的 `ExecState::ready`**：重构时从 `std::atomic<bool>` 退化成普通 `bool`（跨线程无同步，UB），改回原子并在 `trace_exec_failure` 开头补回 `!ready` 守卫。CMake `BOX_IO_SOURCES` 加 `io/path_trace.cpp` |
| 0.8.5-W | `8d7c603` | **improve native io（io/ 模块重构，职责拆分 + 安全化）**：`redirect.cpp` 511→269 行，映射规则抽到新 `redirect_map.{h,cpp}`（纯函数 `map_guest_path`/`path_is_virtual_under`/`reverse_map_path`，注释里点名与 `PathRedirect.java` 必须同步）；`hooks_exec.cpp` 1339→317 行，拆成 `exec_shim.{h,cpp}`（zip 解包/`resolve_guest_shim`/`ShimPaths`）与 `exec_env.{h,cpp}`（`build_exec_env(ExecEnvRequest)`），后者自带 `EnvScratch` 全 `.bss`；`open_filter` 实现从 `hooks_open.cpp` 独立成 `open_filter.cpp`；新增 `hook_call.h`（`pick_original` 多槽取第一个已发布 + `dispatch` 统一「trampoline / 裸 syscall」），12 个 `hooks_*.cpp` 全部改写成「映射 + dispatch」，删掉约 1600 行重复 if/else 与历史注释；`io_util.h` 新增 `base_name()`。**修掉的真 bug**：`hooks_open.cpp` 的 `__open_2`/`__openat_2`/`creat` 用 `dispatch` 转发时参数个数与 fallback 不符（编译期报错，改为显式分支）；`redirect_map.cpp` 的 `belongs_to_host` 对 `/data/data` 本身越界读 `path[12]`（改为要求 `/` 边界）。CMake `BOX_IO_SOURCES` 同步新增 4 个 .cpp |
| 0.8.4-W | `da0a91f` | **fix native crash（io/ 二次加固 + 健壮性 + svc 插桩按消费者选择，对齐 §5.4/§5.5-4.x）**：**真实越界写修复**——`hooked_execve` 组装 envp 时遍历只查 `env_count+1>=kMaxEnv`，但随后追加 `LD_LIBRARY_PATH`/`LD_PRELOAD` 两处 `final_env[env_count++]` **完全无检查**，host 自己 exec（inject_guest_env=false）且调用方带这两个变量时可写穿 `final_env[512]` 踩坏 .bss 邻字段；改为统一 `push_env`（容量 `kMaxEnv-1`）。`g_trace_fd`/`g_trace_lines` 改 `std::atomic<int>`（原先多线程数据竞争+fd 泄漏）。`preload_list_has` 替换 shim 去重的 `strstr`（子串误判漏注入）。**vfork 堆死锁**：open/openat/fopen/freopen/creat/chdir 及全部 dirfd/stat/fs/meta/xattr/dir/link hook 从 `std::string` 改为零分配 `apply_redirect_buf`/`redirect_at_path_buf`（线程局部 8 槽 `PathArena`，`_at_path_buf` 占 2 槽，抗 renameat 双路径与 open→filter→open 重入）；`redirect_at_path` 修「相对路径解析结果被丢弃」语义漏洞；`hooked_realpath` 例外保留 std::string。`hooked_freopen` 无 trampoline 不再返回 nullptr（sys_open+dup2 降级），`fopen/freopen` 校验空 mode 返回 EINVAL。`scandir_at` 比较器改真实转发函数（去函数指针 cast 的 UB）。`sys_getcwd(nullptr,size)` 加 1MB 分配上限。修 `hooked_mkdtemp`/`hooked_mktemp` 返回内部缓冲（悬垂指针，改为返回入参）；`hooks_temp` 六个 hook 补裸 syscall 降级（不再 ENOSYS）；io/syscall 剩余大栈缓冲全改 `thread_local`；`apply_redirect_into` 所有失败路径 `out[0]='\0'`；`scandir_at` 入口清 `*name_list` 并保留 errno；`BinarySyscallFinder` 新增 `is_function_terminator`/`has_terminator_in_head`（svc 站点不再误判短函数）；`capture_code_pages`/`restore_code_pages` 修补 Dobby 的页权限降级；skip 日志限流 8 条。**闪退根因修复**：svc 插桩从“全量”改为“按消费者选择”（`hook_syscall_site` 只装位图里的号、-1 站点跳过），`install_hooks()` 不再无条件登记 `__NR_mprotect`，open 日志默认上限 200→0，无消费者时整条扫描链路短路，A/B 开关 `BOX_VM_SYSCALL_INSTRUMENT_ALL=1` 恢复旧行为（详见 §5.5-4.3） |
| 0.8.3-W | `1783807` | **TODO（Java 侧收尾）**：`ActivityTaskManagerStub` 从 `BinderInvocationStub` 迁移到 `ClassInvocationStub`+`InvocationBridgeBinder`（修 reflect.Proxy 的 CheckJNI abort，见 §3.3/§5.1）；`BinderInvocationStubX.parseParamsFromParcel` 接口描述符错位修复（指针拨回 0，依次试「3 个 int32 头 + String16」/「纯 String16」两种编码，`dataPosition()==dataSize()` 校验，都不匹配则退纯转发）；`ContentProviderDelegate` 改为纯静态方法、删废弃的 `injectHook()`（§5.5-5）；`OsStub`/`Settings`/`HookManager` 调整；`DEVELPOER.md` → `DEVELOPER.md` 改名 |
| 0.8.2 | `b8e5011` | **Finish TODO**：删除空 `TODO` 文件；`libduckdetector.so` 移出 git 跟踪（`git rm --cached`，`.gitignore` 补规则，见 §5.5-6） |
| 0.8.1-W | `fa76a34` | crc 性能：镜像重建 250ms 节流、`ImageReader` 单开多读、`copy_file_range`、匿名跳板改 16KB 批量读、`site_already_patched` 尾部优先 |
| 0.8.00 | `0b7954c` | proguard 规则收拢到 `gradle/consumer-rules.pro`（唯一）+ app release 首开 R8；io hook 表 79→97（新增 `hooks_temp`/`hooks_mnt`）、io 兜底全改裸 syscall、命名去重 |
| 0.7.99 | `be04734` | box-client 去死代码（注解式 hook 四件套 `ProxyMethod`/`ProxyMethods`/`ScanClass`/`ResultStaticMethodProxy`、`onlyProxy`）；`isBadEnv` 收敛为 `default`；`BJobManager` 改继承 `BlackManager`；`ClientServiceManager`/`ClientJobServiceManager` 包名改到 `client.stub` |
| 0.7.98 | `2c7b122` | crc 升级：跳板改写不再依赖扫描时序（巡检线程 + `sweep_anonymous_stubs`）、修 `patch_stub_page` 丢执行权限、`phdr_hider` 隐藏框架库、`crc/README.md` |
| 0.7.97 | `abcdbb1` | server 结构/并发修正：互为索引的表统一锁、单例改 `static final`、`ParcelFileUtils` 收敛四处 Parcel 读写、`removePackageMonitor` 方法体写成了 `add`（真 bug） |
| 0.7.96 | `c325268` | execve 栈溢出修复（`ExecScratch` 全放 `.bss` + 引用数组别名）；`replaceBroadcastUserId` |
| 0.7.95 | `48a5dbe` | 删除 syscall 模块全部诊断日志（只留 LOGE/异常 LOGW） |
| 0.7.94 | `d89ec25` | 修复 `g_visitor` 从未被赋值（dlopen 触发的扫描全部静默失效） |
| 0.7.90–0.7.93-W | `1466bd4`…`bc590dd` | syscall 模块成型：`PatchGuard` 串行化、`is_library_linked` 就绪判据、`hooks/` 拆分、mprotect 按需安装、全量插桩 + 512 位位图运行期分派 |
| 0.7.87–0.7.89 | `170b5c5`…`cdda5ae` | io 重定向 Java 侧（`PathRedirect`）+ native io 雏形；`sys_close`/`sys_read` 裸 syscall（修 vfork 子进程踩父堆） |
| 0.7.84–0.7.86 | `1222b8b`…`40003c6` | `InvocationBridgeBinder` + `ProviderCallBridge`（修 CheckJNI abort 与 Android 16 `IContentProvider$Stub` 缺失） |
| 0.7.66 | `bae7ce4` | libc hook 机制层搬到 `hook/`（`hook_once` / `hook_slot` / `hook/libc`）；删除 `fatal/` 模块 |

## 9. `docs/struct/` 架构文档（2026-11-08 新增，只交付文档、未编译/运行/测试）

按「架构分层 → 分目录 → 分文件」把全仓知识固化成中文 Markdown，共 7 个子目录 + 1 个根 hub、44 个 `.md`。入口 `docs/struct/README.md`，总索引 `docs/struct/90-reference/03-doc-index.md`（列全 44 篇 + 既有 doc/* 文档 + 分角色阅读路径）。结构：`00-overview/`（项目/分层/进程/构建 4 篇）、`10-modules/`（9 个 Gradle 模块逐个代码地图）、`20-java/`（入口/服务端/Hook 框架/代理/Stub/插件/共享层 7 篇）、`30-native/`（概览/Hook 后端/io/hide/syscall/crc/link/VMCore 8 篇）、`40-plugins/`（kirito/boxdebug/example 3 篇）、`50-guides/`（启动链路/硬规则/配置环境变量 3 篇）、`90-reference/`（目录地图/术语表/文档索引 3 篇），每目录一份 README 导航。链接层级铁律：文档在 `docs/struct/<NN>/` = 仓库根第 3 层 → 根文件用 `../../../`、docs/ 用 `../../`、docs/struct/ 用 `../`、同目录用 `./`；根 hub 是第 2 层 → 根文件用 `../../`。校验脚本 `.tmp/check_struct_links.py`（逐个解析相对链接、忽略 http/锚点）。

### 本次逐源码核对发现的「知识库旧条目已落后于当前 HEAD 6014a55 0.8.21」（写文档一律以源码为准，均未改源码）
- **crc 默认未激活**：`Bcore/box-native/src/main/jni/preload.cpp:85` 的 `// register_module("crc", &box::crc::preload_init, 400);` 在工作区与 HEAD **都是注释**；crc 代码仍编进 `libvmpreload.so`（`BOX_CRC_SOURCES` 7 个 .cpp 一个没少）但**默认不注册/不初始化**。§4.6:950 记「已注册/已重新启用」是错的；§4.1:497-498 / §4.8 / §5.2 记「被注释掉/关的」才与源码一致。重新启用需取消该行注释，启用前须按源码复核 §4.6。
- **hook 后端双腿都开**：`Bcore/box-native/src/main/jni/hook/hook_config.h:19` 现为 `kInlineFramework = InlineFramework::kDobby`、`:27` `kPltFramework = PltFramework::kBytehook`，工作区与 HEAD 一致（`git diff` 为空）。§4.2.1 / §8 `0.8.10` 条目记「改回 kNone+kBytehook」已过时。但 `hook_config.h:29-40` 注释说明有效行为仍是「PLT 优先、inline 兜底」：两条腿都配好时 inline 只用于 ① `force_inline` 点 ② PLT 腿不可用（init 失败/模式冲突/任务登记失败 → 整表回退 inline），不是全量 inline（io ~100 符号全量 inline 会改写 libc 代码页、耗尽 ShadowHook island 池）；同符号两腿都命中时 inline 必须先于 PLT、且 PLT 不得把已改写入口当 original 发布（否则无限递归）。所以「普通路线不跑 inline」的行为结论仍成立，只是常量值不同。
- **行号整体漂移（旧版 brief/KB 数字勿直接引用）**：`PluginManager.java` 现 561 行 — `API_VERSION=1`:39、`DISABLED_SUFFIX`:51、`importPlugin`:138、`syncInstalledPlugins`:185、`loadPlugins`:231、`dispatchEvent`:292、`readDescriptor`:377、`apiVersion!=API_VERSION`:390、`requireString(json,"mainClass")`:398、`isValidId`:506（正则 `[A-Za-z][A-Za-z0-9_.-]*`）；`HookManager.java` `injectAll()` 定义 :287、调用 :272；`ActivityManagerStub.createProxyInvocation`:95（非 :94）；`BinderInvocationStubX.getMarshallingBinder`:452（非 :422）。
- **ClientMain.init() 只有 3 行**（`Bcore/box-client/src/main/java/xin/micro/blackbox/client/ClientMain.java:20`）：`VMCore.load()` / `VMCore.fakeBuild()` / `PluginManager.loadPlugins(...)`；全仓 `Loader.hookLog()` 只有定义（`arthook/Loader.java:24`）无调用点，§3.6 的「在 Loader.hookLog() 之后」是旧版。
- **实数订正**：`box-share/src/main/aidl/` 是 **26** 个 `.aidl`（+1 个 `readme.md` 才 27 个文件）；`hook/proxies/` 一级目录 **49** 个（非 50）；`ServiceManager.java:52-64` 只 put **8** 个服务（ACTIVITY/JOB/PACKAGE/STORAGE/USER/LOCATION/NOTIFICATION/LINK），`ServicesNames` 有 10 个常量但 `V_SERVICE` / `ACCOUNT_MANAGER` 未进表（`getService("v_service")` 返回 null；`BindProvider.java:49` 的缺省回退在 BindProvider 而非 ServiceManager 内，且拿不到 binder）；`proxies/` 漏列 `server/location/IBLocationManagerService.aidl`（LOCATION_MANAGER 是已注册服务）；`FixedResultHook` 是 `NotificationManagerStub.java` 内 ~:894 的静态内嵌子类、不是 `base/` 独立文件。
- **BlackBoxCore 初始化顺序**（`Bcore/src/main/java/xin/micro/blackbox/BlackBoxCore.java:146-215`，旧 brief/§3.1 的「Main 分支内 DaemonService.start / :181 / :187」全错）：`doAttachBaseContext` → `:149` HiddenApiBypass → `:153` ProcessCore.init → `:154` getProcessType → `:156-159` Main 分支 `initJarEnv`+`syncInstalledPlugins` → **`:175` DaemonService.start 对所有进程**（注释 :161-174：避开 Android 11+ Cached Apps Freezer「Transaction failed because process frozen」，且必须早于 HookManager.init，否则虚拟 AMS 改写 bindService 致保活失败）→ `:179` 非 Server 走 `DaemonService.keepAlive` / `:185` Server 走 `LinkEncapsulation.init` → `:193-194` BAppClient 分支 `ClientMain.init`+`HookManager.init`。`doCreate():200` 三分支：虚拟进程 `ContentProviderDelegate.init`、主进程 `DaemonService.start`、非 Server `initService`。
- **插件目录与元数据**：`boxplugin.json` 真实在 `plugins/plugin-xxx/src/main/plugin/boxplugin.json`（非模块根 `plugin/`）；三者 `versionCode`：example=1、kirito=2、boxdebug=2；example 的 `name="Example"`、`description="插件模板：加载自带 native 库并打印全部 PluginEvent，复制本目录即可开新插件"`，`doc/plugin_ai.md` 里「示例插件/打印 Hello World 并加载 so」是早期示例值。`plugins/plugin-boxdebug/.../core/HookRecord.java:102-105` 自身栈帧过滤有 **4 个**前缀（`com.boxdebug.` / `xin.micro.blackbox.lsplant.` / `java.lang.Thread` / `java.lang.reflect.`），改包名要同步此处。example 与 kirito 都有 `src/main/cpp/CMakeLists.txt`（含 native 插件、zip 带 `lib/arm64-v8a/*.so`），example 的 `Entry.onLoad` 用 `System.load(绝对路径)` 非 `loadLibrary`；kirito 的 `TencentCompat` 类源码树中不存在、`native-lib.cpp` 只 Dobby hook 自身 `plugin_greeting()` 作演示。
- **HEAD 是 `6014a55 0.8.21 BPackageManager`**（非 `cad1ab5 0.8.11`）；工作区另有 0.8.21+ 未提交改动（hide 策略层、`Bcore/src/main/jni/link/` service 侧、docs/ 等）均属当前源码。提到「知识库条目过时」时写明是**知识库落后于源码**，不是「工作区改动待落地」。
- `.gitignore`（根与 `Bcore/.gitignore`）首行 `@@ -0,0 +1,84 @@` 是 patch 残留别删；`Bcore/bin/` 是被忽略的旧源码副本（grep 噪声）。
- **`BOX_*` 只剩 `BOX_VPID`**：全仓 `getenv` 只有 `preload.cpp` 与 `link/link_client.cpp` 两处，读的都是 `box::kVpidEnvName`；`io/exec_env.cpp` 只丢弃调用方 envp 里的 `BOX_VPID`（`entry_name_is`），`name_has_prefix` 连同 `BOX_IO_`/`BOX_VM_`/`BOX_HIDE_` 前缀过滤已一并删除。`grep 'BOX_IO_'` 现在只会命中 CMake 变量与 include guard。
