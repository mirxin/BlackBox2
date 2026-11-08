# BlackBox 项目架构文档

> 本目录按**架构分层**组织，描述 BlackBox（Android 应用虚拟化 / 多开引擎）的模块划分、
> 进程模型、Java Hook 框架、Native 子系统、插件体系与启动链路。
>
> 文档依据当前工作区源码（HEAD `6014a55 0.8.21 BPackageManager` 及工作区未提交改动）与
> `AGENTS_MEMORY.md` 整理。行号只作定位提示，**按符号名 grep 才是可靠锚点**；代码改动后以源码为准。
> 注意：`AGENTS_MEMORY.md` 的个别条目（如 hook 后端默认常量、crc 注册状态）已落后于当前源码，
> 本套文档在相应处按源码标注了偏差。
> 需要更深的实现细节、根因与踩坑记录，见仓库根 [`AGENTS_MEMORY.md`](../../AGENTS_MEMORY.md)。

---

## 这是什么

BlackBox 是一款 **Android 应用虚拟化引擎**（VirtualApp 风格，深度自研）。它在宿主进程里
通过 Hook 系统服务、替换 `Instrumentation` / `ClassLoader` / `IBinder`、以及 Native 层的
路径重定向与反检测，让访客 APK 以「**免安装**」方式运行在宿主进程 / 子进程中，
并完全掌控被运行的虚拟应用。

- 宿主 App：`xin.micro.blackboxa64`（namespace `xin.micro.blackboxa`）。
- 仅支持 **arm64-v8a**，无 32 位；minSdk 23 / targetSdk 34 / compileSdk 37。
- Java 21 + native C++20；Java 层 Hook、Native 层 Dobby / ByteHook / ShadowHook / LSPlant。
- 代码库已深度定制，**不要照搬 VirtualApp 原版结构**。

---

## 一句话架构

```
宿主 App（UI）
   │ 依赖
   ▼
:app ──> :Bcore（框架门面 + 服务端）──> :box-client（访客侧 Hook 主体）
   │                       │                    │
   │                       │                    ├─> :box-share（共享实体 / AIDL / 路径映射）
   │                       │                    ├─> :android-mirror（隐藏 API 反射镜像）
   │                       │                    └─> :box-native（native .so）
   │                       └─> :box-native（libbmlink.so：link service 侧）
   │
   └─> :plugin-*（插件，compileOnly 依赖 box-client / box-native）
```

三个运行环境进程：宿主主进程 `Main`、服务端 `:black`、访客进程 `:p0..:p99`（`BAppClient`）。
Native 侧 `libvmpreload.so` 通过 `LD_PRELOAD` / `DT_NEEDED` 注入访客进程；`libbmlink.so`
在 `:black` 提供 native link 服务端；`libvmcore.so` 是访客侧 JNI 入口。

---

## 目录导航

| 目录 | 内容 | 适合谁先读 |
|---|---|---|
| [00-overview/](00-overview/README.md) | 全局概览：项目定位、分层架构、进程模型、构建与依赖 | **所有人** |
| [10-modules/](10-modules/README.md) | 逐 Gradle 模块说明（7 个模块 + 插件） | 想定位「代码在哪」 |
| [20-java/](20-java/README.md) | Java 层：框架入口、服务端、Hook 框架、系统服务代理、Stub、插件 ABI | Java / Framework 开发 |
| [30-native/](30-native/README.md) | Native 层：preload 框架、Hook 后端、IO 重定向、反检测、syscall、CRC、link 通道 | Native / 逆向开发 |
| [40-plugins/](40-plugins/README.md) | 插件体系与三个内置插件 | 插件作者 |
| [50-guides/](50-guides/README.md) | 跨层专题：启动链路、硬约束、配置与环境变量 | 动手改代码前 |
| [90-reference/](90-reference/README.md) | 目录地图、术语表、文档索引 | 速查 |

### 快速入口

- 想理解整体分层与依赖 → [00-overview/02-architecture.md](00-overview/02-architecture.md)
- 想理解进程模型与初始化 → [00-overview/03-process-model.md](00-overview/03-process-model.md)
- 想理解一次「点图标启动访客 App」 → [50-guides/01-launch-flow.md](50-guides/01-launch-flow.md)
- 改代码前必须知道的硬规则 → [50-guides/02-hard-rules.md](50-guides/02-hard-rules.md)
- Java Hook 框架全貌 → [20-java/03-hook-framework.md](20-java/03-hook-framework.md)
- Native 子系统全貌 → [30-native/01-overview.md](30-native/01-overview.md)
- Native link 通道 → [30-native/07-link-channel.md](30-native/07-link-channel.md)（完整版见 [`docs/link.md`](../link.md)）
- 插件系统 → [20-java/06-plugin-system.md](20-java/06-plugin-system.md) + [40-plugins/README.md](40-plugins/README.md)

---

## 阅读约定

- 路径一律相对**仓库根**（`/media/micro/WorkSpace/BlackBox-Main`）。
- `Bcore/` 下的 `bin/`、各模块 `build/`、`.cxx/`、`.gradle/`、`.tmp/` 均为构建产物或
  历史副本，文档中的「源码」均指 `src/main/` 下的真实文件。
- **硬约束**（来自 `AGENTS.md` / `DEVELOPER.md`）：只交付代码，不编译 / 运行 / 测试；
  `PathRedirect.java` 与 `io/redirect.cpp` 逻辑必须同步；主项目内禁止使用 lsplant（仅供插件）。
  详见 [50-guides/02-hard-rules.md](50-guides/02-hard-rules.md)。

---

## 相关既有文档

| 文档 | 主题 |
|---|---|
| [`docs/link.md`](../link.md) | Native link service 完整设计（架构 / 协议 / 身份解析 / 共享内存） |
| [`docs/new-native.md`](../new-native.md) | link 提升为必须组件、exec_env 用 vpid 注册的设计备忘 |
| [`doc/AboutLaunchApk2.md`](../../doc/AboutLaunchApk2.md) | 启动访客 App 的完整调用栈 |
| [`doc/AboutLaunchApk.md`](../../doc/AboutLaunchApk.md) | App 启动流程（ActivityStack 视角） |
| [`doc/plugin_ai.md`](../../doc/plugin_ai.md) | 插件系统需求与 `boxplugin.json` 示例 |
| [`doc/Hooks_AboutBinder.md`](../../doc/Hooks_AboutBinder.md) | Binder Hook 机制说明 |
| [`doc/Hooks_About.md`](../../doc/Hooks_About.md) | Hook 机制说明 |
| [`doc/proxyX-readme.md`](../../doc/proxyX-readme.md) | 代理机制说明 |
| [`Bcore/module.md`](../../Bcore/module.md) | 模块依赖分层（含「以 build.gradle 为准」说明） |
| [`AGENTS_MEMORY.md`](../../AGENTS_MEMORY.md) | 系统级知识库：根因、踩坑、硬规则、变更记录 |
| [`DEVELOPER.md`](../../DEVELOPER.md) | 注意事项：io 同步、lsplant 使用边界、无 java space 进程 |
| [`README.md`](../../README.md) | 项目简介与许可证 |
