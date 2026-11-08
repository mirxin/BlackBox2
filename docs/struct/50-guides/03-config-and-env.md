# 03 配置与环境变量总表

本文汇总 BlackBox 的**构建期配置**与**运行期开关**：`gradle.properties` / `settings.gradle` / `buildFeatures` 矩阵 / R8 规则两份文件，以及 native 侧 `getenv("BOX_")` 读到的全部 22 个环境变量、hide 策略 spec 语法、exec 链继承规则、运行期其它开关。定位为「改配置前查这里」的跨层专题速查表；变量名与默认值以 `Bcore/box-native/src/main/jni` 源码里的 `getenv("BOX_")` 字面量为准（行号配符号名，行号会漂移）。

## 职责 / 定位

- **构建期**：所有全局开关集中在仓库根 `gradle.properties`；仓库声明在 `settings.gradle`；各模块 `buildFeatures` 是按需裁剪的矩阵；R8 只有两份规则文件、只有 `app` release 开混淆。
- **运行期**：native 引擎（`libvmpreload.so`）靠 `BOX_*` 环境变量做门控与调试，宿主 JNI 写入一部分，exec 链继承下发一部分；hide 策略另有 `VMCore` 的 JNI 开关与插件文件名开关。
- 与 [02-hard-rules.md](./02-hard-rules.md) 的关系：本篇讲「有哪些开关可调」，那一篇讲「哪些线不能碰」；`BOX_VM_SYSCALL_INSTRUMENT_ALL`、`BOX_HIDE_PROFILE=full` 之类 A/B 开关在那一篇有对应的崩溃根因。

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

配套约束（见 [02-hard-rules.md](./02-hard-rules.md) §E）：`gradle/package-plugin.gradle` 的 `doLast` 不访问 `project.*`（配置缓存违规），`dependsOn` 的 `tasks.named('assembleRelease')` 必须留在 `tasks.register` 配置闭包内，否则 `"Task with name 'assembleRelease' not found in project ':plugin-boxdebug'"`。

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

- `gradle/consumer-rules.pro`：知识库 §7（`AGENTS_MEMORY.md:1406`）记 **25 行**（旧值），当前源码实测 **33 行**（含空行/注释）。内容：`-keepattributes *Annotation*,Signature,InnerClasses,EnclosingMethod` + keep 分组（`xin.micro.blackbox.client.plugins.**` / `lsplant.**` / `client.hook.BinderProxy` / `dexkit.**` / `client.hook.provider.**` / `client.VMCore` / `client.stub.**` / `mirror.**` / `android.accounts.**` / `android.app.**` / `android.content.**` / `android.database.**` / `android.location.**` / `android.net.**` / `android.os.**` / `com.android.internal.**` / `BlackBoxCore` / `entity.**`），以及 0.8.21 起新增的 native link 段（keep `server.LinkNative` / `LinkManager` / `BLinkManagerService` / `ILinkManager` / `ILinkManager$Stub` / `ILinkManager$Stub$Proxy`，注释「JNI 按类名/方法名/签名查找，R8 改名后 `FindClass`/`GetMethodID` 都会失败」）。
- `app/proguard-rules.pro`：实测 **8 行**：`-keep class xin.micro.blackboxa.widget.**` / `App` / `view.**` / `databinding.**`、`-keepattributes SourceFile,LineNumberTable`、`-renamesourcefileattribute SourceFile`、`-dontwarn **`。
- **5 个库模块统一挂** `consumerProguardFiles = [rootProject.file('gradle/consumer-rules.pro')]`：`Bcore/build.gradle:17`、`Bcore/box-client/build.gradle:13`、`Bcore/box-share/build.gradle:13`、`Bcore/box-native/build.gradle:16`、`Bcore/android-mirror/build.gradle:19`。
- **`app` release 是全项目唯一 `minifyEnabled true`**（`app/build.gradle:39`；`debug minifyEnabled false` `:30`）；`shrinkResources` 刻意没开。已删除 `Bcore/{,box-client,box-share,android-mirror}/consumer-rules.pro`、`Bcore/proguard-rules.pro`、`android-mirror/proguard-rules.pro`。
- JNI 全仓只有两处 `FindClass`：`xin/micro/blackbox/client/VMCore` 与 `android/os/Build`；框架自身没有 `Class.forName("xin.micro...")`，唯三字符串类名在 `StubManifest.java:36,40,44`；`hook.proxies.**` 不需整包 keep（`HookManager.injectAll()` 全是 `new XxxStub()` 显式构造）。

#### 1.5 其它构建期硬项

- `app/build.gradle:57-66` `packagingOptions.jniLibs.pickFirsts.add('**/libbytehook.so')` 与 `pickFirsts.add('**/libshadowhook.so')`（另有 `**/libc++_shared.so`）：两个 AAR 同一 ELF 装两份导致 `"2 files found with path 'lib/arm64-v8a/lib….so'"`，AGP 9 `pickFirsts` 只读 Set 无 setter 故用 `.add()`。
- CMake：新增 `.cpp` 必须同步 `BOX_*_SOURCES` 显式列表；`_GNU_SOURCE` 必须写在 `target_compile_definitions`（否则 clang 静默丢弃 PCH）；PCH 不放项目自己的头、Dobby 子目录不加 PCH（vendored `-std=c++11` 与 `-std=c++20 -fexceptions -frtti` 不兼容）。见 [02-hard-rules.md](./02-hard-rules.md) §E。

### 2. 运行期环境变量总表（§4.8，`grep getenv("BOX_")` 共 22 个）

读取位置均在 `Bcore/box-native/src/main/jni/` 下（给符号/文件 + 行号）。「默认值」一列：未设/关/开 描述 `getenv` 返回空时的行为。

按前缀分组恰好 22 个：**VM/svc 6 个**（`BOX_VM_PRELOAD` / `BOX_VM_ALL_EXEC_MEM_SYSCALL_HOOK` / `BOX_VM_SYSCALL_INSTRUMENT_ALL` / `BOX_VM_SYSCALL_SKIP_UNKNOWN_SITES` / `BOX_VM_SYSCALL_DUMP` / `BOX_VM_LOG_OPEN`）、**io 6 个**（`BOX_IO_INTERNAL_PREFIX` / `BOX_IO_EXTERNAL_PREFIX` / `BOX_IO_USER_ID` / `BOX_IO_HOST_PACKAGE` / `BOX_IO_PATH_TRACE` / `BOX_IO_HOOKS_OFF`）、**crc 3 个**（`BOX_CRC_DISABLE` / `BOX_CRC_MODULES` / `BOX_CRC_FILE_REDIRECT`）、**link 2 个**（`BOX_LINK_HIDDEN` / `BOX_LINK_IDENTITY`）、**hide 4 个**（`BOX_HIDE_PROFILE` / `BOX_HIDE_FEATURES` / `BOX_HIDE_OFF` / `BOX_HIDE_ON`）、**hook 1 个**（`BOX_HOOK_DEBUG`）。

> **甄别「看起来像变量但不是」的字符串**：grep 全仓 `BOX_*` 还会命中 ①三个**前缀片段** `BOX_IO_` / `BOX_VM_` / `BOX_HIDE_`（`io/exec_env.cpp:450-452` 用 `name_has_prefix` 遍历调用方 `envp` 过滤旧值、`hide_policy.cpp` 的 Layer 名是完整变量名，二者都不是环境变量本身）②`BOX_*_H` 头文件 include guard ③`BOX_*_SOURCES` / `BOX_NATIVE_JNI_DIR` 等 CMake 变量 ④`BOX_IO_GUEST`（历史遗留、已不读）。这些**都不列入** 22 个环境变量总表。

| # | 变量名 | 作用 | 读取位置（符号 / 文件 : 行号）/ 默认值 |
|---|---|---|---|
| 1 | `BOX_VM_PRELOAD` | 访客 preload 总开关；`vm_preload_init()` 是 `__attribute__((constructor))`，`is_enabled()` **只读这一个变量**；exec 链下发为 `1` | `preload.cpp:157` `is_enabled()`；**默认值：未设 = 不启用**。⚠️ `preload.h:32` 注释「同时兼容旧的 `BOX_IO_GUEST=1`」是**过期注释**，`is_enabled()` 已不读它 |
| 2 | `BOX_VM_ALL_EXEC_MEM_SYSCALL_HOOK` | 打开 `mprotect` → `+X` 扫描监听（装 libc `mprotect` hook） | `syscall/syscall_scan.cpp:811`、`io/hooks_exec.cpp:203`；**默认关** |
| 3 | `BOX_VM_SYSCALL_INSTRUMENT_ALL` | A/B 恢复全量插桩（给所有 svc 站点装 patch，含 `-1`），只用于定位「插桩改写字节导致闪退」 | `syscall/syscall_hook.cpp:116`；**默认关**（开了会触发 Mod AOB `"expected 1 match, found 0"` → SIGSEGV，见 02 篇 §F） |
| 4 | `BOX_VM_SYSCALL_SKIP_UNKNOWN_SITES` | 只跳过静态号解不出的 `-1` 站点（老 A/B 保留兼容） | `syscall/syscall_hook.cpp:98`；**默认关** |
| 5 | `BOX_VM_SYSCALL_DUMP` | `BinarySyscallFinder` 打 `"SVC DUMP"` | `syscall/BinarySyscallFinder.cpp:202`；**默认关** |
| 6 | `BOX_VM_LOG_OPEN` | `open` 打印上限：`0` 关 / `all` 不限 | `syscall/hooks/open.cpp:64` 与 `:222`（`kDefaultLogLimit` 已从 200 → 0）；**默认 0** |
| 7 | `BOX_IO_INTERNAL_PREFIX` | 访客内部目录前缀（IO 重定向配置，exec 下发 / 宿主由 JNI 写入） | `io/io_install.cpp:239`；**默认：由宿主设置**（未设时无映射） |
| 8 | `BOX_IO_EXTERNAL_PREFIX` | 访客外部目录前缀 | `io/io_install.cpp:240`；同上 |
| 9 | `BOX_IO_USER_ID` | 访客 userId | `io/io_install.cpp:241`；同上 |
| 10 | `BOX_IO_HOST_PACKAGE` | 宿主包名 | `io/io_install.cpp:242`；同上 |
| 11 | `BOX_IO_PATH_TRACE` | io 映射轨迹写到 `<internal_prefix>/path_trace.log` | `io/io_install.cpp:258`；**默认关** |
| 12 | `BOX_IO_HOOKS_OFF` | 安装时跳过的 libc 符号，逗号分隔（二分定位用） | `io/io_install.cpp:200`；**默认未设** |
| 13 | `BOX_CRC_DISABLE` | 关闭 crc 模块 | `crc/crc_init.cpp:23`；**默认关**。当前 crc 本身没注册（`register_builtin_modules()` 里 crc=400 被注释掉），这条暂时无意义 |
| 14 | `BOX_CRC_MODULES` | crc 目标模块列表 | `crc/crc_image.cpp:224`；**默认 `libc.so,libart.so`** |
| 15 | `BOX_CRC_FILE_REDIRECT` | 关闭「磁盘→镜像」重定向 | `crc/crc_filehook.cpp:223`；**默认开** |
| 16 | `BOX_HOOK_DEBUG` | PLT 腿把 bytehook / shadowhook 切 debug 日志 | `hook/shadowhook/shadowhook_backend.cpp:19` + `hook/bytehook/bytehook_backend.cpp:35`；**默认关** |
| 17 | `BOX_LINK_HIDDEN` | link 兼容层逗号分隔需隐藏 so 短名（preload 阶段先按它过滤 maps，连上 service 后由服务端权威名单覆盖） | `link/link_client.cpp:461`；**默认未设** |
| 18 | `BOX_LINK_IDENTITY` | link 兼容层 `vuid,userId,baseVUid,packageName,processName`（不设也行，socket 通道靠 `SO_PEERCRED` + 祖先链归属） | `link/link_client.cpp:506`；**默认未设** |
| 19 | `BOX_HIDE_PROFILE` | hide 策略档位 `minimal \| default \| full`（`full` = 旧行为含 VMA 合并+内存换页+整条删模块；`none` 彻底关） | `hide/hide_policy.cpp:290`；**默认 `default`**（`kDefaultHideFeatures`） |
| 20 | `BOX_HIDE_FEATURES` | hide 策略掩码/名单**替换当前值**（也由 exec 下发继承，十进制掩码） | `hide/hide_policy.cpp:316` `apply_layer("BOX_HIDE_FEATURES", kReplace)`；**默认未设** |
| 21 | `BOX_HIDE_OFF` | 关指定 hide 项，逗号分隔（如 `merge,memreplace,probe`），在 `FEATURES` 之后生效 | `hide/hide_policy.cpp:317` `apply_layer("BOX_HIDE_OFF", kDisable)`；**默认未设** |
| 22 | `BOX_HIDE_ON` | 打开指定 hide 项，在 `OFF` 之后生效 | `hide/hide_policy.cpp:318` `apply_layer("BOX_HIDE_ON", kEnable)`；**默认未设** |

> **`BOX_IO_GUEST` 已废弃**：全仓只剩注释代码，运行时不再读取；`preload.h:32` 那句「同时兼容旧的 `BOX_IO_GUEST=1`」是过期注释，别照它排查 `BOX_VM_PRELOAD` 门控问题。

#### 2.1 hide 策略 spec 语法（`hide_policy.{h,cpp}`）

- 8 位 `uint32_t` 掩码：`kHideMapsFilter(1<<0 开)` / `kHideMapsMerge(1<<1 关)` / `kHideMapsCrossProcess(1<<2 关)` / `kHideMemoryReplace(1<<3 关)` / `kHideProbeModule(1<<4 关)` / `kHideModuleDisguise(1<<5 开)` / `kHideFakeProp(1<<6 开)` / `kHideFakeBuild(1<<7 开)`。
- `kDefaultHideFeatures = MapsFilter | ModuleDisguise | FakeProp | FakeBuild`（`hide_policy.h:56-57`）；`kMinimalHideFeatures = kHideMapsFilter`；`kHideAllFeatures` 全 8 位 = 旧行为。
- **名字/别名**（`kFeatureNames`，`hide_policy.cpp:30-39`）：`maps-filter`(maps, mapfilter, filter, hiddenlibs) / `maps-merge`(merge, coalesce) / `maps-cross-process`(crossproc, cross) / `mem-replace`(mem, memory, anon, memreplace) / `probe-module`(probe, vat) / `module-disguise`(disguise, phdr, name) / `fake-prop`(prop, property) / `fake-build`(build)；集合名 `all`/`full`、`none`/`off`/`0`、`default`、`minimal`；也接受纯十进制或 `0x` 十六进制掩码（`parse_mask`，`:90`）。
- **切分字符**（`is_separator`，`:85-87`）：`,` / 空格 / `\t` / `+` / `|` / `;`；`-x` / `--x` 表示「关」（`:195-202` 允许双横线，单个 `-` 前缀表示反向）。未知 token 只 `LOGW` 不报错（`:312`）。
- **四变量按序叠加**（`apply_hide_environment()`，`:287-320`）：`BOX_HIDE_PROFILE`（`:290` `getenv("BOX_HIDE_PROFILE")` 定基线）→ `BOX_HIDE_FEATURES`（`kReplace` 完整替换）→ `BOX_HIDE_OFF`（`kDisable` 关）→ `BOX_HIDE_ON`（`kEnable` 开）。后三者由 `apply_layer(const char *name, ParseMode)`（`:303`）在 `:304` 调 `getenv(name)` 读取（`:316-318` 三次）；三个 spec 都在副本上算，只有真认出至少一项才提交（写错一个名字不该让整个 hide 变成「什么都不做」，那会让注入库重新暴露在 maps 里）。
  - 注意区分两种「按前缀」：`BOX_HIDE_*` 前缀片段（`BOX_HIDE_`）用在 `io/exec_env.cpp:450-452` 的 `name_has_prefix(...)` —— 那是遍历调用方 `envp` **丢弃**旧 `BOX_IO_*`/`BOX_VM_*`/`BOX_HIDE_*` 值时用的过滤；而 `hide_policy.cpp` 读取自身四个变量用的是**完整变量名**的 `getenv`，不是遍历 `environ` 叠加。
- **`normalize()` 两不变量**（`:258-266`，环境变量与 JNI 两条设置路径共用出口）：①「没有 `maps-filter` 就没有 `merge` / `mem-replace`」；②「开 `merge` 必带 `maps-cross-process`」。
- 运行期入口：`VMCore.setHideFeatures(int)` / `getHideFeatures()`（`Bcore/box-native/src/main/java/xin/micro/blackbox/client/VMCore.java:75` / `:77`，JNI `vmcore.cpp:165` / `:180`）。`VMCore.java:72` 注释提醒：调用前建议先 `getHideFeatures()` 取出当前值再按位修改，否则会整体覆盖。**已装 hook 不会卸载**，关掉只是回调里不再改写。

#### 2.2 exec 链继承（io/exec_env.cpp）

- `hooked_execve`（`io/hooks_exec.cpp:211`）用 `g_argv_busy.exchange(true)` 抢 `ArgvScratch g_argv`，出口 `finish()` 先 `store(false)` 再 `exec_final`；`ArgvScratch` 与 `EnvScratch`（约 60KB）全放 `.bss`，不要再往栈上加 `PATH_MAX` 数组。
- `exec_env.cpp:28` `constexpr size_t kInjectedEnvEntries = 10;` —— 下发 **10 项** env（`:26` 注释：`BOX_VM_PRELOAD + syscall_hook_env + 4 个 BOX_IO_* + BOX_HIDE_FEATURES + LD_LIBRARY_PATH + LD_PRELOAD`，再留一点余量）：
  1. `BOX_VM_PRELOAD=1`（`:473`）
  2. `BOX_HIDE_FEATURES=<十进制掩码>`（`:422-437` `push_hide_features`，缓冲 `EnvScratch::box_hide_entry[64]`）
  3. 至多 6 个其它 `BOX_*`（syscall_hook_env 等）
  4. 4 个 `BOX_IO_*`（`:481-513`）
  5. `LD_LIBRARY_PATH` / `LD_PRELOAD`（`:517-536`）
- **旧值丢弃**：`:449-454` 丢弃调用方旧 `BOX_IO_*` / `BOX_VM_*` / `BOX_HIDE_*`。原因：bionic `getenv` 取第一个匹配项，不丢旧值会盖住新下发的 `BOX_HIDE_FEATURES`，策略继承失效。
- `build_exec_env` 返回 `nullptr`（`:540` overflow/不可用）→ 沿用原 `envp` 并记 `"env-overflow"` 轨迹；失败轨迹写 `<internal_prefix>/exec_trace.log`，限 200 行（`kTraceLineLimit`），只用 `write(2)`。
- 三件提前消费：shebang 解释器路径 / ELF `DT_RUNPATH` → `LD_LIBRARY_PATH` / SELinux（`linker64 PROGRAM ARGS` 代跑，`kSystemLinkerPath="/system/bin/linker64"`）。

#### 2.3 docs/new-native.md 的 vpid 注册设计（设计稿，非当前实现）

[docs/new-native.md](../../new-native.md)（6 行备忘）提出未来方向，与当前 `exec_env` 下发 10 项 **并存**，不要当成已落地事实：

- 将 link 在 native 中提升为**必须组件、优先加载**；
- `Bcore/box-native/src/main/jni/io/exec_env.cpp` 构造 `LD_PRELOAD` 不再传一堆环境变量，**只传一个 `vpid`**；
- PRELOAD 正式开始时直接向 service 注册并传递 `vpid`，由 service 根据 `vpid` 发放 `clientconfig`；
- 等获取到 `clientconfig` 后再继续 PRELOAD。

当前实现仍是 §2.2 的「下发 10 项 env + socket 注册 + `SO_PEERCRED` 祖先链解析」。完整 link 设计见 [docs/link.md](../../link.md)。

### 3. 运行期其它开关

| 开关 | 作用 | 位置 / 注意 |
|---|---|---|
| `VMCore.setHideFeatures(int)` / `getHideFeatures()` | 运行期改 hide 策略掩码，改完立刻重跑自检 | `Bcore/box-native/src/main/java/xin/micro/blackbox/client/VMCore.java:75` / `:77`；已装 hook 不卸载；调用前先 `getHideFeatures()` 再按位改，否则整体覆盖 |
| 插件文件开关 `.disable` | 启用/禁用插件 = 改文件名 `<id>.zip` ↔ `<id>.zip.disable` | `Bcore/box-client/src/main/java/xin/micro/blackbox/client/plugins/PluginManager.java:51` `DISABLED_SUFFIX = ".disable"`；无状态文件，状态由文件名推导；`loadPlugins` 只扫 `.zip`，`getInstalledPlugins` 两种后缀都扫，`syncInstalledPlugins` 不把 `.zip.disable` 同步进 cache 并清理残留 = 「禁用后重启虚拟应用即不生效」实现点；禁用前已运行进程不卸载；`importPlugin` 先写 `<id>.zip.importing` 再改名 |
| `BOX_HOOK_DEBUG` | 把 bytehook / shadowhook PLT 腿切 debug 日志 | 见 §2 表 #16；`shadowhook_backend.cpp:19` + `bytehook_backend.cpp:35` |
| `register_builtin_modules()` 里 crc=400 注释行 | 调试「crc 是否崩溃主因」的二分开关 | `preload.cpp:78`（6f692e0 起注释掉）；crc 代码仍编译进 `libvmpreload.so` 但不初始化，要启用取消注释该行 |
| 模块优先级 | hide=100 / io=200 / syscall=300 / crc=400 / link=500 | `preload.cpp:70` `register_builtin_modules()`；link 最后因要接管 hide 的 maps 行过滤器 |
| 插件 `apiVersion` / 七字段 / `id == zip 名` | 加载期硬校验，不是运行期开关但常在配置排查里一起查 | 见 [02-hard-rules.md](./02-hard-rules.md) §D 与 [10-modules/plugins.md](../10-modules/plugins.md) |

## 硬约束 / 陷阱

- **`BOX_IO_GUEST` 只剩注释代码、运行时不读**；`preload.h:32` 的兼容说明是过期注释。把 `BOX_VM_PRELOAD` 门控问题归因到 `BOX_IO_GUEST` 会白查。
- **exec 链必须丢弃旧 `BOX_IO_*` / `BOX_VM_*` / `BOX_HIDE_*`**：bionic `getenv` 取第一个匹配项，不丢会被父进程旧值盖住新下发的 `BOX_HIDE_FEATURES`。
- **`docs/new-native.md` 是设计稿**：「只传一个 vpid、由 service 发放 clientconfig」尚未落地；当前实现仍是下发 10 项 env + socket 注册。
- **R8 规则只有两份、release 只有 `app` 开混淆**：给库模块单独加 `minifyEnabled`、另建规则文件、或删 `consumer-rules.pro` 的 native link 段，都会让 `FindClass` / `GetMethodID` 在 release 崩。
- **`gradle/consumer-rules.pro` 行数**：知识库记 25 行（旧值），当前源码 33 行；别按旧行数去核对文件是否被改过。
- **`_GNU_SOURCE` / CMake 显式源文件列表 / `pickFirsts.add` / 注入库三处** 都是构建期硬项，详见 [02-hard-rules.md](./02-hard-rules.md) §E。
- **hide 策略四变量按序叠加 + `normalize()` 两不变量**：手写 `BOX_HIDE_FEATURES` 十进制掩码时也要过 `normalize()`，「开 merge 不带 cross-process」会被自动纠正；`none` 只适合排查「到底是不是 hide 干的」。

## 相关文件 / 延伸阅读

- 同目录：[README.md](./README.md)、[01-launch-flow.md](./01-launch-flow.md)、[02-hard-rules.md](./02-hard-rules.md)
- 分层文档：[30-native/04-hide.md](../30-native/04-hide.md)、[30-native/03-io-redirect.md](../30-native/03-io-redirect.md)、[30-native/07-link-channel.md](../30-native/07-link-channel.md)、[00-overview/04-build-and-deps.md](../00-overview/04-build-and-deps.md)、[10-modules/plugins.md](../10-modules/plugins.md)
- 仓库根：gradle.properties（[../../../gradle.properties](../../../gradle.properties)）、settings.gradle（[../../../settings.gradle](../../../settings.gradle)）、build.gradle（[../../../build.gradle](../../../build.gradle)）、AGENTS_MEMORY.md（[../../../AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md)，§2 构建 / §4.8 环境变量 / §7 参考）、DEVELOPER.md（[../../../DEVELOPER.md](../../../DEVELOPER.md)）
- 既有设计文档：docs/new-native.md（[../../new-native.md](../../new-native.md)）、docs/link.md（[../../link.md](../../link.md)）
