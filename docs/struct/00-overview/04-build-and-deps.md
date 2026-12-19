# 04 · 构建与依赖

> 把根配置、10 个 Gradle 模块、各模块 `buildFeatures`、prefab 依赖、产物形态与 native 构建坑
> 集中成一张「改构建前先看」的清单。模块职责见 [02-architecture.md](./02-architecture.md)，
> 硬规则见 [../50-guides/02-hard-rules.md](../50-guides/02-hard-rules.md)。

## 职责 / 定位

本篇是**构建系统的事实表**：版本常量在哪、模块怎么 include、哪些开关不能改回去、
依赖是怎么被 prefab / AAR 拉进来的、最终打成什么产物。所有数值以根配置文件与
各模块 `build.gradle` 为准。

## 关键内容

### Gradle 模块清单（宿主 + 独立插件工程）

宿主工程 `settings.gradle` 只 include 核心模块：
`:Bcore`、`:Bcore:android-mirror`、`:Bcore:lib-lsplant`、`:Bcore:box-share`、
`:Bcore:box-client`、`:Bcore:box-server`、`:Bcore:box-native`、`:app`。

**插件已独立为 `box-plugins/` 工程**，有自己的 `build.gradle`、`settings.gradle`、
`gradle.properties`、`gradlew`、`gradle/plugin-common.gradle`、`gradle/package-plugin.gradle`。
它把宿主库模块按源码 include 进来（`projectDir` 指回 `../Bcore/...`，模块路径仍保持
`:Bcore:box-share` 等），因此插件里的 `compileOnly project(':Bcore:xxx')` 不变：

| box-plugins 内 Gradle 路径 | 源码目录 | 说明 |
|---|---|---|
| `:plugin-kirito` | `box-plugins/plugin-kirito/` | 插件（含 native） |
| `:plugin-boxdebug` | `box-plugins/plugin-boxdebug/` | 插件（纯 Java） |
| `:plugin-example` | `box-plugins/plugin-example/` | 插件模板 |
| `:plugin-xposed` | `box-plugins/plugin-xposed/` | 插件（Xposed API） |
| `:plugin-cfxf` | `box-plugins/plugin-cfxf/` | 插件（碰撞体读取） |
| `:plugin-mc` | `box-plugins/plugin-mc/` | 插件（TexInject 移植） |

> 插件目录在 `box-plugins/` 下，但**插件工程的 Gradle 路径仍是扁平的 `:plugin-x`**（不是
> `:plugins:plugin-x`）。构建插件要在 `box-plugins/` 目录执行它自己的 wrapper：
> `cd box-plugins && ./gradlew :plugin-kirito:packagePlugin`。
> 新增插件需要同时改 `box-plugins/settings.gradle` 的 `include` 与 `projectDir` 两行。
> 宿主 `rootProject.name = "BlackBox"`，插件工程 `rootProject.name = "box-plugins"`。

### 根 `build.gradle` 关键版本

| 常量 / 配置 | 值 | 位置 |
|---|---|---|
| AGP | `com.android.tools.build:gradle:9.2.1` | `build.gradle:11` `buildscript.dependencies.classpath` |
| Java release | `options.release = 21` | `build.gradle:22-24` `tasks.withType(JavaCompile).configureEach` |
| `compileSdkVersion` | `37` | `build.gradle:40` `ext` |
| `targetSdkVersion` | `34` | `build.gradle:41` |
| `minSdk` | `23`（= Android 6，`minSdkVersion` 是它的别名） | `build.gradle:42-43` |
| `buildToolsVersion` | `"37.0.0"` | `build.gradle:44` |
| `ndkVersion` | `"28.2.13676358"` | `build.gradle:45` |
| `cmakeVersion` | `"3.22.1"` | `build.gradle:46` |
| `hiddenApiBypassVersion` | `'6.2'` | `build.gradle:49` |
| `versionName` / `versionCode` | `'1.0'` / `1` | `build.gradle:36-37`（实际发布版本号写在 commit message） |

`buildscript{}` 的仓库**不能**搬到 `dependencyResolutionManagement`——它解析的是构建脚本自身的
classpath，早于 settings 生效（`build.gradle:19-20` 注释）。`clean` 任务用
`tasks.register('clean', Delete) { delete rootProject.layout.buildDirectory }`（`build.gradle:28-30`），
不用已废弃的 `rootProject.buildDir`。

### 仓库解析（`settings.gradle` 的 `dependencyResolutionManagement`）

- `repositoriesMode.set(RepositoriesMode.PREFER_SETTINGS)`（`settings.gradle:29`）：以 settings 里的
  仓库为准，project 里残留的 `repositories{}` 只警告、不报错、也不再生效。
- 仓库顺序（`settings.gradle:31-40`）：**前三项是 aliyun 镜像**（`google` / `central` / `public`），
  放前面让国内网络先命中，避免每个构件都先去 `google()` / `mavenCentral()` 超时一次；
  其后是 `google()`、`mavenCentral()`、`maven { url = 'https://jitpack.io' }`。
- 收敛背景：原来 root `build.gradle` 的 `allprojects{}` 与 `app/build.gradle` 各写了一份完全相同的
  6 个仓库，10 个模块各建一套 `RepositoryHandler`，纯属重复配置（`settings.gradle:1-4` 注释）。

### `gradle.properties` 构建性能开关

| 项 | 值 | 原因（`gradle.properties` 注释 / `AGENTS_MEMORY.md` §2.2） |
|---|---|---|
| `org.gradle.jvmargs` | `-Xmx3072m -XX:MaxMetaspaceSize=768m` | 10 个模块 + AGP 9 + D8 常驻，2g 时 dexing 反复 Full GC；本机 4 核 10G、swap 常年满，堆再大会换页 |
| `org.gradle.parallel` | `true` | 各库模块 javac / native 配置互不依赖，可重叠 |
| `org.gradle.configuration-cache` | `true` | 输入没变时跳过整个配置阶段 |
| `org.gradle.configuration-cache.problems` | `warn` | AGP 万一有配置期不兼容，只降级为「本次不复用」，不让构建失败 |
| `org.gradle.caching` | `true` | javac / aidl / dexing / 资源产物跨构建复用 |
| `org.gradle.configureondemand` | **已删除** | 与配置缓存不兼容、切碎 task graph，与 parallel 相互拖累；**别顺手加回来** |
| `android.useAndroidX` / `android.nonTransitiveRClass` | `true` / `true` | AndroidX / 非传递 R 类 |

> 全项目**未开 core library desugaring**（`app/build.gradle` 无 `coreLibraryDesugaringEnabled`），
> 且 minSdk 23 < 24 → 不能用 `java.util.function.*`、Stream、`List.of` 等；
> `DexingWithClasspathTransform` 的 27.4s 也因此消不掉（`AGENTS_MEMORY.md` §2.2）。

### 各模块 `buildFeatures` 开关

| 模块 | 开关 | 原因 |
|---|---|---|
| `app` | `viewBinding = true`（**必须留着**）、`buildConfig = false` | 全仓库无任何 `BuildConfig` 引用（已 grep）；关掉后 `generateDebugBuildConfig` NO-SOURCE。`dataBindingGenBaseClassesDebug` 不是 databinding，viewBinding 也走它，消不掉 |
| `app` | `release` 唯一开启 R8（`minifyEnabled true`，debug 与库模块全 `false`） | 规则来源 `gradle/consumer-rules.pro`（库模块 `consumerProguardFiles` 合并）+ `app/proguard-rules.pro` |
| `Bcore` | `aidl = false`、`buildConfig = false`、`prefab = true` | 该模块 0 个 `.aidl`；prefab 为 link CMake 提供依赖 |
| `box-client` | `aidl = false`、`prefab = true` | 0 个 `.aidl` |
| `box-share` | `aidl = true`、`buildConfig = false`、`prefab = true` | **唯一开 aidl 的模块**（共享 AIDL 接口） |
| `box-native` | `prefab = true` | 暴露 prefab 给插件 / 宿主编译 |
| `lib-lsplant` | `prefab = true` | `Bcore/lib-lsplant/build.gradle`，AAR 由 `artifacts.add("default", file("lsplant-6.4-331-standalone.aar"))` 发布 |

> 库模块 debug/release 一律 `minifyEnabled = false`，混淆只在 `:app` 的 release 构建发生一次。

### native prefab 依赖（`Bcore/box-native/build.gradle`）

| 依赖 | 版本 / 形态 | 作用 |
|---|---|---|
| `com.bytedance:bytehook` | `1.1.2`（prefab `bytehook::bytehook`） | PLT/GOT hook 后端 |
| `com.bytedance.android:shadowhook` | `2.0.1`（prefab `shadowhook::shadowhook`） | inline hook 后端 |
| `org.lsposed.lsplt:lsplt` | `2.1`（prefab `lsplt::lsplt`，2023-03 后无新版） | 可选的第二个 PLT/GOT hook 后端 |
| `org.luckypray:dexkit` | `2.2.0`（`api`，排除 `dev.rikka.ndk.thirdparty:cxx`） | 静态 dex 分析 / 反混淆；`api` 是因为插件 `compileOnly :Bcore:box-native` 需要看见 `org.luckypray.dexkit.*` |
| `com.fpliu.ndk.pkg.prefab.android.21:xz` | `5.2.5` | xz prefab |
| `project(':Bcore:lib-lsplant')` | AAR（`lsplant-6.4-331-standalone.aar`） | LSPlant，仅供插件使用 |
| 本地 vendored Dobby | `Bcore/box-native/Dobby-latest` | inline hook / instrumentation，由 CMake 子项目构建 |

> `hook/hook.h` 里 `class box::Hook` 的 `static constexpr` 常量 `kInlineFramework` / `kPltFramework`
> 只决定**谁真的下 hook**（编译期常量，运行期没有开关），
> 四个库（Dobby / ByteHook / ShadowHook / LSPlt）无条件编译链接进 `libvmpreload.so`
> （`AGENTS_MEMORY.md` §4.2.1）。当前默认 `kInlineFramework = kDobby` +
> `kPltFramework = kBytehook`：普通符号走 PLT，`force_inline` 点与 PLT 不可用时走 inline。

### `app` 的 `packagingOptions` pickFirsts 三件套

`app/build.gradle:55-68`，AGP 9 新 DSL 里 `pickFirsts` 是只读 Set，用 `.add()` 而非 `+=`：

```
pickFirsts.add('**/libc++_shared.so')
pickFirsts.add('**/libbytehook.so')
pickFirsts.add('**/libshadowhook.so')
```

LSPlt 的 AAR 只有 `prefab/`、没有 `jni/`（不像 ByteHook / ShadowHook 两处都有），
所以不需要为 `liblsplt.so` 加第三条 pickFirst。

原因：ByteHook / ShadowHook 的 AAR 同时提供两份同名 `.so`——`jni/<abi>/libxxx.so`
（strip 过的发布版）与 `prefab/modules/xxx/libs/android.<abi>/…`（带 debug_info、未 strip），
两者 BuildID 完全一致，是同一份二进制。`box-native` 通过 prefab 参与 CMake 链接，
AGP 会把 prefab 那一份复制进 `library_jni`，于是与 AAR 自带 `jni/` 目录重复 → 同名 ELF 冲突，
必须 pickFirst。`libc++_shared.so` 同理（多个 prefab / NDK STL 来源）。

### 产物形态

| 目标 | 产物 | 说明 |
|---|---|---|
| `:app` | **宿主 APK** | `applicationId xin.micro.blackboxa64`，内含库模块 dex / resources / `.so`；release 跑 R8 |
| `:Bcore` / `:box-*` / `:android-mirror` / `:lib-lsplant` | AAR（库模块） | `com.android.library`，不打成独立 APK |
| `:plugin-*`（在 `box-plugins/` 工程内） | **zip，不是 APK** | `cd box-plugins && ./gradlew :plugin-kirito:packagePlugin` → `box-plugins/plugin-kirito/build/outputs/plugin/kirito.zip`，含 `boxplugin.json` + `classes.dex` + `lib/arm64-v8a/*.so`（有 native 时）；公共脚本见 [`box-plugins/gradle/plugin-common.gradle`](../../../box-plugins/gradle/plugin-common.gradle) |

> 插件三条不能破的约定（`AGENTS_MEMORY.md` §2.1）：① 依赖只能用 `compileOnly`
> 引 `:Bcore:box-share` / `:Bcore:box-client` / `:Bcore:box-native`；② 不能开混淆（debug/release
> 都钉死 `minifyEnabled false`，宿主按 `boxplugin.json` 的 `*EntryClass` 字符串反射加载）；
> ③ `boxplugin.json` 的 `id` 必须等于 zip 文件名。

### native PCH 坑（改 CMake / 加 `.cpp` 前必读）

`Bcore/box-native/src/main/jni/CMakeLists.txt` 用 PCH 给 59 个 TU 省去反复解析 libc/NDK/STL 头：

```cmake
target_precompile_headers(vmpreload PRIVATE .../prefix.h)
target_precompile_headers(vmcore    PRIVATE .../prefix_vmcore.h)
target_compile_definitions(vmpreload PRIVATE _GNU_SOURCE)
target_compile_definitions(vmcore    PRIVATE _GNU_SOURCE)
```

- **`_GNU_SOURCE` 必须写在 `target_compile_definitions` 里**，不能只写在 `prefix.h`：
  有 15 个 TU 在文件第一行自己 `#define _GNU_SOURCE`（带 `#ifndef` 守卫）。命令行没有
  `-D_GNU_SOURCE` 时，那些 TU 在自己 define 之后进入 GNU 模式，与 PCH 记录的宏状态不符 →
  **clang 静默丢弃 PCH**，编译照常成功、只是完全没加速。
- PCH 里不要放项目自己的头（`log.h`、`io/io.h` 之类）：改得勤，一改 PCH 失效 = 全量重编。
- Dobby 子目录不要加 PCH：vendored 代码 `-std=c++11`，与 vmpreload 的
  `-std=c++20 -fexceptions -frtti` 不兼容。

**新增 `.cpp` 必须同步 CMake 显式源文件列表**（`BOX_HOOK_SOURCES` / `BOX_IO_SOURCES` /
`BOX_HIDE_SOURCES` / `BOX_SYSCALL_SOURCES` / `BOX_CRC_SOURCES` / `BOX_LINK_SOURCES` /
`BOX_PRELOAD_SOURCES`），否则链接期 undefined（`AGENTS_MEMORY.md` §4）。
另注意改 `Bcore/box-native/build.gradle` 的 CMake `arguments` 会让 `.cxx` 换 hash 目录 →
native 全量重编（`AGENTS_MEMORY.md` §2.2）。

## 硬约束 / 陷阱

- **插件依赖只能 `compileOnly`**、**不能开混淆**、**`boxplugin.json` 的 id = zip 名**。
- **产物是 zip 不是 APK**，插件 Gradle 路径平铺 `:plugin-xxx`。
- **不要加回 `org.gradle.configureondemand`**；**不要改 `_GNU_SOURCE` 的定义位置**。
- **新增 `.cpp` 同步 CMake 列表**；不要动 `buildscript{}` 的仓库声明。
- **只交付代码 / 文档，不编译、不运行、不测试**（[`AGENTS.md`](../../../AGENTS.md)）。

## 延伸阅读

| 链接 | 内容 |
|---|---|
| [./02-architecture.md](./02-architecture.md) | 分层、依赖表、三个 `.so` |
| [./03-process-model.md](./03-process-model.md) | 进程模型 |
| [../10-modules/README.md](../10-modules/README.md) | 逐 Gradle 模块代码地图 |
| [../50-guides/02-hard-rules.md](../50-guides/02-hard-rules.md) | 改代码前的硬规则 |
| [../../../box-plugins/gradle/plugin-common.gradle](../../../box-plugins/gradle/plugin-common.gradle) | 插件公共构建脚本（compileOnly / zip / 无混淆） |
| [../../../settings.gradle](../../../settings.gradle) | 10 个 include + 插件 FLAT 路径 + 仓库解析 |
| [../../../build.gradle](../../../build.gradle) | 根版本常量 `ext` |
| [../../../gradle.properties](../../../gradle.properties) | 构建性能开关 |
| [../../../AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md) | §2 构建 / §2.1 插件约定 / §2.2 性能与 PCH / §4 native 源文件列表 |
| [../../../Bcore/module.md](../../../Bcore/module.md) | 模块依赖分层说明 |
