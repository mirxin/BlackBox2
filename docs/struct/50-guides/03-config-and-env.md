# 03 配置与环境变量总表

本文汇总 BlackBox 的**构建期配置**与**运行期开关**：`gradle.properties` / `settings.gradle` / `buildFeatures` 矩阵 / R8 规则两份文件，以及 native 侧 `getenv` 读到的全部环境变量（只有一个）、exec 链继承规则、运行期其它开关。**hide 已经没有任何可配置项**（能力集合是编译期常量，见 §2.1）。定位为「改配置前查这里」的跨层专题速查表；变量名与默认值以 `Bcore/box-native/src/main/jni` 源码里的 `getenv("BOX_")` 字面量为准（行号配符号名，行号会漂移）。

> **只剩一个环境变量**：native 侧整个仓库里读 `BOX_*` 的只有 `box::kVpidEnvName`（`BOX_VPID`），两处读取点。目录前缀 / user id / 宿主包名 / 身份 / 隐藏名单全部由宿主 `:black` 进程的 link service 按 vpid 下发（clientconfig）。**hide 没有任何配置项**（既没有环境变量，也没有 JNI 入口）。

## 职责 / 定位

- **构建期**：所有全局开关集中在仓库根 `gradle.properties`；仓库声明在 `settings.gradle`；各模块 `buildFeatures` 是按需裁剪的矩阵；R8 只有两份规则文件、只有 `app` release 开混淆。
- **运行期**：native 引擎（`libvmpreload.so`）只有 `BOX_VPID` 一个环境变量做门控，其余配置一律走 link service 的 clientconfig。**没有 hide 策略开关，也没有 `VMCore` 的 hide JNI**。
- 与 [02-hard-rules.md](./02-hard-rules.md) 的关系：本篇讲「有哪些开关可调」，那一篇讲「哪些线不能碰」。

## 关键内容

### 1. 构建期配置

#### 1.1 gradle.properties（`../../../gradle.properties`）

| 配置项 | 值 / 行号 | 作用与原因 |
|---|---|---|
| `org.gradle.jvmargs` | `-Xmx3072m -XX:MaxMetaspaceSize=768m`（`:14`） | 从 `-Xmx2048m` 提到 3g：10 个模块、AGP 9 + D8 常驻，2g 时 dexing 阶段反复 Full GC；Metaspace 显式上限免反复扩容 |
| `org.gradle.parallel` | `true`（`:22`） | 各库模块 `compileDebugJavaWithJavac` / native 配置互不依赖，串行是 8.2s+11.7s+5.9s+4.0s 一路排，并行可重叠 |
| `org.gradle.configuration-cache` | `true`（`:28`） | 输入没变时跳过整个配置阶段（profile 里 Configure(ing) Projects 9.99s，`:app` 占 7.4s） |
| `org.gradle.configuration-cache.problems` | `warn`（`:29`） | AGP/脚本万一配置期不兼容，只降级为「本次不复用」并警告，**不**让构建失败 |
| `org.gradle.caching` | `true`（`:33`） | javac / aidl / dexing / 资源处理产物跨构建复用，clean 后重建、切分支收益最大 |
| `org.gradle.configureondemand` | **已删除**（`:35-36`） | 与配置缓存不兼容、切碎 task graph（只配置被点名的 project），与 `parallel` 相互拖累。禁止加回 |
| `android.useAndroidX` | `true`（`:41`） | AndroidX 包结构 |
| `android.nonTransitiveRClass` | `true`（`:44`） | 非传递 R 类，减小 R 体积 |

配套约束（见 [02-hard-rules.md](./02-hard-rules.md) §E）：`box-plugins/gradle/package-plugin.gradle` 的 `doLast` 不访问 `project.*`（配置缓存违规），`dependsOn` 的 `tasks.named('assembleRelease')` 必须留在 `tasks.register` 配置闭包内，否则 `"Task with name 'assembleRelease' not found in project ':plugin-boxdebug'"`。

#### 1.2 settings.gradle（仓库根）

- `dependencyResolutionManagement` `PREFER_SETTINGS`（`:26-29`）：仓库声明收敛到 settings，`buildscript{}` 的仓库不能搬（它解析构建脚本自身 classpath，`:20` 注释）。
- aliyun 镜像（google / central / public）优先（`:34-36`），随后 `google()` / `mavenCentral()` / `jitpack`（`:37-39`）。

#### 1.3 buildFeatures 开关矩阵

| 模块 | 配置 | 原因 |
|---|---|---|
| `app/build.gradle:48-53` | `viewBinding=true`（**必须留**）、`buildConfig=false` | 无 `BuildConfig` 引用；`dataBindingGenBaseClassesDebug` 1.3s 不是 databinding，无布局用 `<layout>` 根标签但该 task 消不掉 |
| `Bcore/build.gradle:50-55` | `aidl=false`、`buildConfig=false` | `Bcore` 下 0 个 `.aidl` |
| `Bcore/box-client/build.gradle:28-30` | `aidl=false` | 同上 |
| `Bcore/box-share/build.gradle:28-30` | `aidl=true` | 有 AIDL 源 |
| `Bcore/android-mirror/build.gradle:33-34` | `aidl=true` | 有 AIDL 源 |
| 全项目 | `compileOptions` `VERSION_21` / `options.release = 21`（根 `build.gradle:23`） | Java 21；`minSdk 23` 且未开 core library desugaring → 不能用 `java.util.function.*` / `Stream` / `List.of` |
| 全项目 | `minSdk 23` / `targetSdk 34` / `compileSdk 37` / `buildToolsVersion 37.0.0` / AGP 9.2.1 / NDK 28.2.13676358 / CMake 3.22.1（根 `build.gradle:11`） | 仅 `arm64-v8a` |

#### 1.4 R8 / 混淆：只有两份规则文件

- `gradle/consumer-rules.pro`：当前源码实测 **84 行**（含空行/注释；`0.9.7-W` 之前是 33 行，之后陆续加了解释性注释与 native binder 段）。内容：`-keepattributes *Annotation*,Signature,InnerClasses,EnclosingMethod` + keep 分组（`xin.micro.blackbox.share.plugins.**` / `lsplant.**` / `kotlin.**` / `kotlinx.coroutines.**` / `dexkit.**` / `client.hook.provider.**` / `client.VMCore` / `client.stub.**` / `mirror.**` / `android.accounts.**` / `android.app.**` / `android.content.**` / `android.database.**` / `android.location.**` / `android.net.**` / `android.os.**` / `com.android.internal.**` / `BlackBoxCore` / `entity.**`），**native binder 拦截段**（keep `client.hook.NativeBinderInterceptor` / `NativeBinderRegistry` / `NativeBinderRegistry$Interface` / `client.hook.binder.**` / `client.hook.proxies.pm.PackageManagerStub`，并新增 `-keep class * extends xin.micro.blackbox.client.hook.BinderMethodHook { *; }` —— R8 合并/改名 hook 子类会破坏 `beforeHook` 的覆写关系与 `returnsNullResult()` 判定），以及 native link 段（keep `server.link.LinkNative` / `LinkEncapsulation` / `BLinkManagerService` / `ILinkManager` / `ILinkManager$Stub` / `ILinkManager$Stub$Proxy`，注释「JNI 按类名/方法名/签名查找，R8 改名后 `FindClass`/`GetMethodID` 都会失败」）。

> **已删除的 keep 规则**：`client.hook.BinderProxy`（该类随动态代理体系整体删除）。
- `app/proguard-rules.pro`：实测 **8 行**：`-keep class xin.micro.blackboxa.widget.**` / `App` / `view.**` / `databinding.**`、`-keepattributes SourceFile,LineNumberTable`、`-renamesourcefileattribute SourceFile`、`-dontwarn **`。
- **5 个库模块统一挂** `consumerProguardFiles = [rootProject.file('gradle/consumer-rules.pro')]`：`Bcore/build.gradle:17`、`Bcore/box-client/build.gradle:13`、`Bcore/box-share/build.gradle:13`、`Bcore/box-native/build.gradle:16`、`Bcore/android-mirror/build.gradle:19`。
- **`app` release 是全项目唯一 `minifyEnabled true`**（`app/build.gradle:39`；`debug minifyEnabled false` `:30`）；`shrinkResources` 刻意没开。已删除 `Bcore/{,box-client,box-share,android-mirror}/consumer-rules.pro`、`Bcore/proguard-rules.pro`、`android-mirror/proguard-rules.pro`。
- JNI 全仓只有两处 `FindClass`：`xin/micro/blackbox/client/VMCore` 与 `android/os/Build`；框架自身没有 `Class.forName("xin.micro...")`，唯三字符串类名在 `StubManifest.java`；`hook.proxies.**` 不需要**整包** keep（`NativeBinderInterceptors` 全是 `XxxStub.register()` 显式调用），但 `BinderMethodHook` 的**子类**需要（见上面那条 `-keep class * extends …BinderMethodHook`）。

#### 1.5 其它构建期硬项

- `app/build.gradle:57-66` `packagingOptions.jniLibs.pickFirsts.add('**/libbytehook.so')` 与 `pickFirsts.add('**/libshadowhook.so')`（另有 `**/libc++_shared.so`）：两个 AAR 同一 ELF 装两份导致 `"2 files found with path 'lib/arm64-v8a/lib….so'"`，AGP 9 `pickFirsts` 只读 Set 无 setter 故用 `.add()`。
- CMake：新增 `.cpp` 必须同步 `BOX_*_SOURCES` 显式列表；`_GNU_SOURCE` 必须写在 `target_compile_definitions`（否则 clang 静默丢弃 PCH）；PCH 不放项目自己的头、Dobby 子目录不加 PCH（vendored `-std=c++11` 与 `-std=c++20 -fexceptions -frtti` 不兼容）。见 [02-hard-rules.md](./02-hard-rules.md) §E。

### 2. 运行期环境变量（`grep getenv`）

读取位置均在 `Bcore/box-native/src/main/jni/` 下。读 `BOX_*` 的只有两处：`preload.cpp:106`
（`Preload::is_enabled()`）与 `link/link_client.cpp:418`（`resolve_vpid()`），两处读的都是同一个
变量，且都通过 `box::kVpidEnvName` 常量而非字面量。除此之外 `crc/crc_snapshot.cpp:408-409`
读的 `TMPDIR` / `TMP` / `TEMP` / `HOME` / `EXTERNAL_STORAGE` 是标准临时目录探测（`kTmpDirCandidates[]`），与框架配置无关。

| 变量名 | 作用 | 读取位置 / 默认值 |
|---|---|---|
| `BOX_VPID` | 唯一的引导变量（`box::kVpidEnvName`，`vm_vpid.h`）。`exec` 出去的子进程带着**父进程的 vpid**；preload 构造函数据此判定「这是一个虚拟进程」并把它当作 `isChild` 上报给 link service，由 service 现分配一个自己的 vpid 并回下 clientconfig | `preload.cpp:106` `Preload::is_enabled()`、`link/link_client.cpp:418` `resolve_vpid()`；**未设 / `strtol` 失败 = 非虚拟进程**。写入点只有 `exec/exec_env.cpp`（取值来自 `Io::redirect_snapshot()->vpid`） |

目录前缀、user id、宿主包名、身份、隐藏名单一律由 link service 按 vpid 下发
（见 [07-link-channel.md](../30-native/07-link-channel.md)）。**任何新配置都不许再加环境变量**：
一旦加回来就重新变成「配置散落在 exec 链上」的老问题。

> **甄别「看起来像变量但不是」的字符串**：grep 全仓 `BOX_*` 还会命中 ①`BOX_*_H` 头文件
> include guard ②`BOX_*_SOURCES` / `BOX_NATIVE_JNI_DIR` 等 CMake 变量。这些**都不列入**
> 环境变量总表。

#### 2.1 hide：没有配置项（编译期常量）

`hide/hide_policy.{h,cpp}` **已删除**，随之删除的还有：`uint32_t` 7 位掩码（`kHideMapsFilter` /
`kHideMapsMerge` / `kHideMapsCrossProcess` / `kHideMemoryReplace` / `kHideModuleDisguise` /
`kHideFakeProp` / `kHideFakeBuild`）、`kDefaultHideFeatures` / `kMinimalHideFeatures` /
`kHideAllFeatures`、`set_hide_features()` / `hide_features()` / `hide_feature_enabled()` /
`hide_features_to_string()` / `normalize()` / `apply_hide_environment()`、`std::atomic<uint32_t> g_features`。

**hide 现在没有任何入口可配** —— 既没有环境变量，也没有 JNI（`native_setHideFeatures` /
`native_getHideFeatures` 一并删除）。能力集合是编译期常量，全部无条件生效：

| 能力 | 落地文件 | 可关闭？ |
|---|---|---|
| `/proc/self/maps` 行过滤 | `hide/map_hider.cpp` | 否 |
| `dl_iterate_phdr` 伪装（只换 `dlpi_name`） | `hide/phdr_hider.cpp` | 否 |
| 系统属性伪装 | `hide/fake_prop.cpp` | 否 |
| `android.os.Build` 伪装 | `hide/fake_build.cpp`（JNI 入口 `native_fakeBuild()`） | 否 |

已永久移除、**不要重新引入**：maps VMA 合并（`kHideMapsMerge`）、内存换匿名页
（`kHideMemoryReplace`，原 `hide/memory_hider.{h,cpp}`）、跨进程（`kHideMapsCrossProcess`）。
详见 [../30-native/04-hide.md](../30-native/04-hide.md)。

> 同理，下面这些**运行期开关也全部删除**（行为改由编译期常量决定）：
> `Hide::set_map_hider_enabled(bool)`（`verify_map_view()` 改为在 `install_map_hider()` 内自动跑一次）、
> `Io::set_path_trace_enabled()` / `trace_path_map`（整个 path-trace 特性移除）、
> `Syscall::set_all_executive_mem_syscall_hook()` / `is_all_executive_mem_syscall_hook_enabled()` /
> `set_exec_mem_hook_installer()` / `ExecMemHookInstaller` / `box_vm_set_all_executive_mem_syscall_hook()` /
> `box_vm_is_...`（改成 `Syscall::kAllExecutiveMemSyscallHook = true`）、
> `Crc::file_redirect_enabled()`。
> 唯一幸存的是 `Preload::is_enabled()` —— 它是 `BOX_VPID` 的 env 门，不是开关。

#### 2.2 exec 链继承（`exec/exec_env.cpp`）

- `Io::hooked_execve`（实现已搬到 `exec/hooks_exec.cpp`，声明仍在 `io/io.h`）用 `g_argv_busy.exchange(true)` 抢 `ArgvScratch g_argv`，
  出口 `finish()` 先 `store(false)` 再 `exec_final`；`ArgvScratch` 与 `EnvScratch`（约 60KB）
  全放 `.bss`，不要再往栈上加 `PATH_MAX` 数组。
- `exec/exec_env.cpp` `kInjectedEnvEntries = 4`（预留余量）。实际下发只有这几样：
  1. `BOX_VPID=<n>`（唯一引导变量）
  2. `LD_LIBRARY_PATH` / `LD_PRELOAD`（shim 注入机制）
- **旧值丢弃**：`exec/exec_env.cpp` 只丢弃调用方 envp 里的 `BOX_VPID`（`entry_name_is(..., kVpidEnvName)`）。原因：bionic `getenv`
  取第一个匹配项，不丢旧值会盖住新下发的值。
- `build_exec_env` 返回 `nullptr`（溢出 / 不可用）→ 沿用原 `envp` 并记 `"env-overflow"` 轨迹；
  失败轨迹写 `<internal_prefix>/exec_trace.log`，限 200 行（`kTraceLineLimit`），只用 `write(2)`。
- 三件提前消费：shebang 解释器路径 / ELF `DT_RUNPATH` → `LD_LIBRARY_PATH` /
  SELinux（`linker64 PROGRAM ARGS` 代跑，`kSystemLinkerPath="/system/bin/linker64"`）。
- 子进程拿到 `BOX_VPID` 后走「上报父 vpid → service 分配新 vpid → 回下 clientconfig」这条路，
  详见 [07-link-channel.md](../30-native/07-link-channel.md) 的「子孙进程」。

### 3. 运行期其它开关

| 开关 | 作用 | 位置 / 注意 |
|---|---|---|
| 插件文件开关 `.disable` | 启用/禁用插件 = 改文件名 `<id>.zip` ↔ `<id>.zip.disable` | `Bcore/box-share/src/main/java/xin/micro/blackbox/share/plugins/PluginManager.java` `DISABLED_SUFFIX = ".disable"`；无状态文件，状态由文件名推导；`loadPlugins` 只扫 `.zip`，`getInstalledPlugins` 两种后缀都扫，`syncInstalledPlugins` 不把 `.zip.disable` 同步进 cache 并清理残留 = 「禁用后重启虚拟应用即不生效」实现点；禁用前已运行进程不卸载；`importPlugin` 先写 `<id>.zip.importing` 再改名 |
| `register_builtin_modules()` 里加/删 crc 那一行 | 调试「crc 是否崩溃主因」的二分开关 | `preload.cpp:41` `register_builtin_modules()`；**源码里当前根本没有 crc 行**（不是注释）。crc 代码仍编译进 `libvmpreload.so` 但不初始化；要启用请**新增** `Preload::register_module("crc", &Crc::preload_init, 400);` |
| 模块优先级 | link=0 / hide=100 / io=200 / syscall=300（**crc 未注册**） | `preload.cpp:41` `register_builtin_modules()`；link 排最前，因为其余模块都要在拿到 clientconfig 之后才能按正确的前缀/名单初始化 |
| 插件 `apiVersion` / 七字段 / `id == zip 名` | 加载期硬校验，不是运行期开关但常在配置排查里一起查 | 见 [02-hard-rules.md](./02-hard-rules.md) §D 与 [10-modules/plugins.md](../10-modules/plugins.md) |

## 硬约束 / 陷阱

- **只有 `BOX_VPID` 一个环境变量**：`grep getenv` 全仓只剩三处 —— `preload.cpp:106`、`link/link_client.cpp:418`（都读 `box::kVpidEnvName`）与 `crc/crc_snapshot.cpp:408-409`（标准临时目录探测，不是框架配置）。任何新加的环境变量都会重新变成「配置散落在环境里」的老问题，应当走 clientconfig。
- **exec 链必须丢弃调用方旧 `BOX_VPID`**：bionic `getenv` 取第一个匹配项，不丢会被父进程旧值盖住新下发的值。
- **R8 规则只有两份、release 只有 `app` 开混淆**：给库模块单独加 `minifyEnabled`、另建规则文件、或删 `consumer-rules.pro` 的 native link 段，都会让 `FindClass` / `GetMethodID` 在 release 崩。
- **`gradle/consumer-rules.pro` 行数**：当前源码 84 行（`0.9.7-W` 前 33 行）；别按旧行数去核对文件是否被改过。
- **`BinderMethodHook` 子类的 keep 规则不能删**：`hook/proxies/**` 下 61 个文件里有 150 多处
  `extends BinderMethodHook` 的 hook 类，它们带 `ThreadLocal` 状态、靠 `returnsNullResult()`
  覆写判定截断语义，R8 合并/改名会让 hook 静默失效（且不报错）。规则是
  `-keep class * extends xin.micro.blackbox.client.hook.BinderMethodHook { *; }`。
- **`_GNU_SOURCE` / CMake 显式源文件列表 / `pickFirsts.add` / 注入库三处** 都是构建期硬项，详见 [02-hard-rules.md](./02-hard-rules.md) §E。
- **hide 没有运行期开关**：7 位掩码、`normalize()` 两不变量、`native_setHideFeatures` / `native_getHideFeatures` 全部删除，能力集合是编译期常量。要改隐藏行为只能改 `hide/` 源码重编。
- **不要再加运行期 boolean 开关**：`set_map_hider_enabled` / `set_path_trace_enabled` / `set_all_executive_mem_syscall_hook` / `file_redirect_enabled` 都是被显式删掉的，别加回来。

## 相关文件 / 延伸阅读

- 同目录：[README.md](./README.md)、[01-launch-flow.md](./01-launch-flow.md)、[02-hard-rules.md](./02-hard-rules.md)
- 分层文档：[30-native/04-hide.md](../30-native/04-hide.md)、[30-native/03-io-redirect.md](../30-native/03-io-redirect.md)、[30-native/07-link-channel.md](../30-native/07-link-channel.md)、[00-overview/04-build-and-deps.md](../00-overview/04-build-and-deps.md)、[10-modules/plugins.md](../10-modules/plugins.md)
- 仓库根：gradle.properties（[../../../gradle.properties](../../../gradle.properties)）、settings.gradle（[../../../settings.gradle](../../../settings.gradle)）、build.gradle（[../../../build.gradle](../../../build.gradle)）、AGENTS_MEMORY.md（[../../../AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md)，§2 构建 / §4.8 环境变量 / §7 参考）、DEVELOPER.md（[../../../DEVELOPER.md](../../../DEVELOPER.md)）
- 既有设计文档：docs/link.md（[../../link.md](../../link.md)）
