# 01 · 项目定位

> BlackBox 是什么、跑在什么环境、由哪些技术堆起来。
> 这是 `00-overview/` 的第一篇，给后面所有文档提供公共上下文；分层见
> [02-architecture.md](./02-architecture.md)，构建版本见 [04-build-and-deps.md](./04-build-and-deps.md)。

## 职责 / 定位

BlackBox（黑盒）是一款 **Android 应用虚拟化 / 多开引擎**，VirtualApp 风格的深度自研实现。
它在宿主 App 内 Hook 系统服务、替换 `Instrumentation` / `ClassLoader` / `IBinder`，配合 Native 层的
路径重定向与反检测，让访客 APK（如 `cn.kuwo.player`、Termux、游戏）以「**克隆 + 免安装运行**」
的方式跑在宿主进程 / 子进程里，宿主能完全掌控被运行的虚拟应用（仓库根
[`README.md`](../../../README.md) 原文：「可以在 Android 上克隆、运行虚拟应用，拥有免安装运行能力」）。

> **代码库已深度定制，不要照搬 VirtualApp 原版结构。** 本仓库的模块划分、进程模型、hook 后端、
> native link 通道都是自研/重构过的；遇到与原版不一致时，以当前源码与
> [`AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md) 为准。

## 关键内容

### 基本身份

| 项 | 值 | 来源 |
|---|---|---|
| 宿主包名（applicationId） | `xin.micro.blackboxa64` | `app/build.gradle` 的 `defaultConfig.applicationId`（默认配置节） |
| namespace | `xin.micro.blackboxa`（`:app`）、`xin.micro.blackbox`（`:Bcore`）等，各模块各自声明 | 各模块 `build.gradle` 的 `android.namespace` |
| 开源协议 | Apache License 2.0（Copyright 2021 Milk） | [`README.md`](../../../README.md) |
| ABI | **仅 `arm64-v8a`**，无 32 位 | `app/build.gradle` / `Bcore/build.gradle` / `Bcore/box-native/build.gradle` 的 `ndk.abiFilters` |
| SDK | minSdk 23（Android 6）/ targetSdk 34 / compileSdk 37 | 根 `build.gradle` 的 `ext`：`minSdk = 23`、`targetSdkVersion = 34`、`compileSdkVersion = 37` |
| 语言 | Java 21（`options.release = 21`）+ native C++20 | 根 `build.gradle` `tasks.withType(JavaCompile)`；`box-native/CMakeLists.txt` 的 `-std=c++20` |

### 技术栈总表

| 平面 | 组件 | 作用 | 事实锚点 |
|---|---|---|---|
| Java 层 Hook | `NativeBinderRegistry` + `BinderMethodHook` + `hook/binder/NativeBinderInterceptors` + `hook/binder/NativeCalls` + `android-mirror` 反射镜像 | 在访客进程里替换 `Instrumentation` / `ClassLoader`，并按接口描述符在 native 的 `IPCThreadState::transact` 上拦截 AMS/PMS 等全部 62 个系统服务（**无 `java.lang.reflect.Proxy`**） | `Bcore/box-client/src/main/java/xin/micro/blackbox/client/hook/` 下的 `HookManager` / `NativeBinderRegistry` / `binder/` / `proxies/` / `delegate/`；`Bcore/box-native/src/main/jni/binder/`；`Bcore/android-mirror/` |
| Java 隐藏 API | HiddenApiBypass（LSPosed） | `HiddenApiBypass.addHiddenApiExemptions("")` 放开 Android 9+ 隐藏 API 限制 | `Bcore/src/main/java/xin/micro/blackbox/BlackBoxCore.java` 的 `doAttachBaseContext()`；`Bcore/build.gradle` 的 `hiddenApiBypassVersion = '6.2'` |
| Native inline hook | Dobby（vendored `Dobby-latest`） | inline 补丁 / `DobbyInstrument`（`svc #0` 插桩）；`force_inline` 点的兜底后端 | `Bcore/box-native/src/main/jni/hook/dobby_backend.cpp`；`hook/hook.h` 的 `Hook::kInlineFramework` |
| Native PLT/GOT hook | ByteHook 1.1.2 | 默认 PLT 后端，改访客 so 的 GOT 槽拦截 libc 调用 | `Bcore/box-native/build.gradle` 的 `com.bytedance:bytehook:1.1.2`；`hook/hook.h` 的 `Hook::kPltFramework = PltFramework::kBytehook` |
| Native PLT/GOT hook | LSPlt 2.1 | 可选的第二个 PLT 后端，按 (dev, inode) 定位 ELF 显式提交，之后加载的 so 由本项目的加载观察者补 | `Bcore/box-native/build.gradle` 的 `org.lsposed.lsplt:lsplt:2.1`；`hook/lsplt_backend.cpp` |
| Native inline hook | ShadowHook 2.0.1 | 可选的 inline 后端（arm64 入口 4 字节跳转 / MULTI 模式） | `Bcore/box-native/build.gradle` 的 `com.bytedance.android:shadowhook:2.0.1`；`hook/shadowhook_backend.cpp` |
| Java 方法 hook | LSPlant（`lib-lsplant` 模块，AAR 封装） | **仅供插件使用**，主项目（Bcore）内禁止使用 | `Bcore/lib-lsplant/build.gradle`；[`DEVELOPER.md`](../../../DEVELOPER.md) 与 `AGENTS_MEMORY.md` §2 |
| 反混淆 / 定位 | DexKit 2.2.0 | 静态 dex 分析，运行时定位被混淆的类 / 方法 / 字段 | `Bcore/box-native/build.gradle` 的 `api('org.luckypray:dexkit:2.2.0')` |
| 隐藏 API 镜像 | `android-mirror` 模块（Java 包名 `mirror.*`，文件按 `android/...` 路径铺开） | `android.*` 隐藏 API 的 `RefClass` / `RefMethod` / `Singleton` 反射镜像；配合 `HiddenApiBypass.addHiddenApiExemptions("")` 使用 | `Bcore/android-mirror/`；[10-modules/android-mirror.md](../10-modules/android-mirror.md) |

> 注：`hiddenApiBypassVersion = '6.2'` 在根 `build.gradle` 的 `ext` 里，实际依赖由
> `Bcore/build.gradle` 的 `implementation "org.lsposed.hiddenapibypass:hiddenapibypass:$..."` 引入。

### 核心能力清单

- **多开 / 应用虚拟化**：同一 APK 可安装多份、按 userId 隔离，访客进程 `:p0..:p99` 承载虚拟应用。
- **系统服务 Hook**：AMS / PMS / Job / Location / User / Storage 等虚拟服务端，Java 层代理 + Stub 注入。
- **Native 路径重定向**：`Bcore/box-native/src/main/jni/io/` 约 100 个 libc 符号 + 
  `Bcore/box-share/src/main/java/xin/micro/blackbox/PathRedirect.java` 的 Java 实现（两份逻辑必须同步，
  见 [`DEVELOPER.md`](../../../DEVELOPER.md)）。
- **反检测**：`Bcore/box-native/src/main/jni/hide/`（maps / phdr 视图伪装）、`crc/`（完整性校验对抗）、
  `syscall/`（`svc #0` 观察点）。
- **插件体系**：`box-plugins/plugin-kirito` / `plugin-boxdebug` / `plugin-example`，插件产物是 zip 不是 APK，
  `compileOnly` 依赖 `box-client` / `box-native`（详见 [04-build-and-deps.md](./04-build-and-deps.md)）。

## 硬约束 / 陷阱

- **不要照搬 VirtualApp 原版**：模块名、依赖方向、进程名、native 注入方式都已重构。
- **仅 `arm64-v8a`**：不要引入 32 位 so 或假设 32 位访客可用。
- **主项目内禁用 LSPlant**：按 [`DEVELOPER.md`](../../../DEVELOPER.md)，`lsplant` 只供插件使用，
  主项目（Bcore）内极其不建议 / 禁止使用（调试需要可临时用）。
- **只交付代码 / 文档，不编译、不运行、不测试**（[`AGENTS.md`](../../../AGENTS.md)）。
  验证靠静态检查，日志由开发者手动编译运行后发回。

## 延伸阅读

| 链接 | 内容 |
|---|---|
| [./02-architecture.md](./02-architecture.md) | 分层架构、依赖表、两大平面、三个 `.so` |
| [./03-process-model.md](./03-process-model.md) | `ProcessType` 与初始化顺序 |
| [./04-build-and-deps.md](./04-build-and-deps.md) | 模块清单、版本常量、prefab 依赖 |
| [../../../README.md](../../../README.md) | 仓库根 `README.md`（项目简介 / Apache-2.0） |
| [../../../Bcore/module.md](../../../Bcore/module.md) | 模块依赖分层（含「以 build.gradle 为准」说明） |
| [../../../AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md) | 系统级知识库（§1 项目是什么 / §4 native / §8 变更） |
| [../../../DEVELOPER.md](../../../DEVELOPER.md) | 必须遵守的两条（io 同步、lsplant 限制、无 java space 事实） |
| [../../doc/plugin_ai.md](../../doc/plugin_ai.md) | 插件系统需求与 `boxplugin.json` 示例 |
