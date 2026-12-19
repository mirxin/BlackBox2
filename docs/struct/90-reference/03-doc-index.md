# 03-doc-index — 文档索引

> 一张可查表：把**本套 `docs/struct/` 全系列** + **仓库既有设计文档**编在一起，
> 末尾给分角色阅读路径。所有链接相对本文件所在目录 `docs/struct/90-reference/`：
> 到 `docs/struct/` 用 `../`，到 `docs/` 用 `../../`，到仓库根用 `../../../`。

---

## (1) 本套 `docs/struct/` 系列

按目录列出全部文件，每个文件一句话主题。全局 hub 是 [docs/struct/README.md](../README.md)。

### 根层

| 文件 | 一句话主题 |
|---|---|
| [README.md](../README.md) | 全局导航 hub：架构一句话、目录导航、快速入口、阅读约定 |

### 00-overview/ — 全局概览

| 文件 | 一句话主题 |
|---|---|
| [README.md](../00-overview/README.md) | 本层导航：项目定位与四篇概览的读法 |
| [01-project.md](../00-overview/01-project.md) | 项目是什么、宿主/访客、支持 ABI 与版本基线 |
| [02-architecture.md](../00-overview/02-architecture.md) | 分层架构与模块依赖、一句话调用方向 |
| [03-process-model.md](../00-overview/03-process-model.md) | `Main` / `:black` / `:pN` 三进程模型与初始化时序 |
| [04-build-and-deps.md](../00-overview/04-build-and-deps.md) | 构建配置、Gradle 模块、依赖与产物总览 |

### 10-modules/ — 逐模块代码地图

| 文件 | 一句话主题 |
|---|---|
| [README.md](../10-modules/README.md) | 逐模块导航 + 真实依赖总表 + 约定/陷阱 |
| [app.md](../10-modules/app.md) | `:app` 宿主 UI、清单、唯一 APK 与 R8 |
| [Bcore.md](../10-modules/Bcore.md) | `:Bcore` 门面 `BlackBoxCore`、服务端与 `libbmlink.so` |
| [android-mirror.md](../10-modules/android-mirror.md) | `:Bcore:android-mirror` 隐藏 API 反射镜像 |
| [box-share.md](../10-modules/box-share.md) | `:Bcore:box-share` 共享实体 / AIDL / `PathRedirect` |
| [box-client.md](../10-modules/box-client.md) | `:Bcore:box-client` 访客侧 Hook 主体 |
| [box-native.md](../10-modules/box-native.md) | `:Bcore:box-native` 两个 .so 与 jni 子目录 |
| [lib-lsplant.md](../10-modules/lib-lsplant.md) | `:Bcore:lib-lsplant` 仅 AAR、仅供插件 |
| [plugins.md](../10-modules/plugins.md) | `:plugin-*` 三个插件模块的 Gradle 层与产物 |

### 20-java/ — Java 层

| 文件 | 一句话主题 |
|---|---|
| [README.md](../20-java/README.md) | Java 层导航：入口→服务端→Hook→Stub→插件→共享 |
| [01-core-entry.md](../20-java/01-core-entry.md) | `BlackBoxCore` / `BClient` 等框架入口与启动分支 |
| [02-server.md](../20-java/02-server.md) | `:black` 里各 `BxxxManagerService` 服务端 |
| [03-hook-framework.md](../20-java/03-hook-framework.md) | `IInjectHook` / `HookManager`（6 个注入器）/ `NativeBinderRegistry` / `BinderMethodHook` / `NativeCalls` / CheckJNI 硬规则 |
| [04-hook-proxies.md](../20-java/04-hook-proxies.md) | `proxies/` 各系统服务 `register()` 范式、Binder 编解码、服务 hook 现状 |
| [05-stub-components.md](../20-java/05-stub-components.md) | StubActivity/Service/Provider/Job/Receiver 占位组件 |
| [06-plugin-system.md](../20-java/06-plugin-system.md) | 插件 ABI、加载、启停、事件派发 |
| [07-share-layer.md](../20-java/07-share-layer.md) | `box-share` 共享实体 / AIDL / 路径映射 |

### 30-native/ — Native 层

| 文件 | 一句话主题 |
|---|---|
| [README.md](../30-native/README.md) | Native 层导航与两库三进程全景 |
| [01-overview.md](../30-native/01-overview.md) | `libvmpreload.so` / `libvmcore.so` / `libbmlink.so` 与 preload 框架 |
| [02-hook-backend.md](../30-native/02-hook-backend.md) | PLT(ByteHook/LSPlt) / inline(Dobby/ShadowHook) 后端与 `Hook::Slot` |
| [03-io-redirect.md](../30-native/03-io-redirect.md) | `io/` 100 个 libc 符号的路径重定向与 execve |
| [04-hide.md](../30-native/04-hide.md) | `hide/` 编译期常量能力集合（无运行期开关）、maps 行过滤、fail-open |
| [05-syscall.md](../30-native/05-syscall.md) | `syscall/` `svc #0` 插桩与 AOB 扫描约束 |
| [06-crc.md](../30-native/06-crc.md) | `crc/` 镜像文件、`ImageTable` 三缓冲、磁盘侧伪装 |
| [07-link-channel.md](../30-native/07-link-channel.md) | `link/` socket 控制面 + 共享内存数据面（完整版见 [`docs/link.md`](../../link.md)） |
| [08-vmcore-and-lsplant.md](../30-native/08-vmcore-and-lsplant.md) | `vmcore.cpp` JNI 入口与 LSPlant 封装边界 |
| [09-xdl.md](../30-native/09-xdl.md) | `xDL` + `common/xdl-bridge.c`：绕命名空间查 hidden 符号的唯一入口 |
| [10-binder-interception.md](../30-native/10-binder-interception.md) | `binder/` native 拦 `IPCThreadState::transact`，取代 `java.lang.reflect.Proxy` |

### 40-plugins/ — 插件体系

| 文件 | 一句话主题 |
|---|---|
| [README.md](../40-plugins/README.md) | 插件体系总览、七类 ABI、三铁律与 zip 产物 |
| [01-plugin-kirito.md](../40-plugins/01-plugin-kirito.md) | `plugin-kirito`：QQ 检测修补（含 native） |
| [02-plugin-boxdebug.md](../40-plugins/02-plugin-boxdebug.md) | `plugin-boxdebug`：调试浮窗（纯 Java） |
| [03-plugin-example.md](../40-plugins/03-plugin-example.md) | `plugin-example`：最小插件模板（三入口） |
| [04-plugin-xposed.md](../40-plugins/04-plugin-xposed.md) | `plugin-xposed`：Xposed 支持插件（原 `Bcore/box-xposed` 模块） |

### 50-guides/ — 跨层专题

| 文件 | 一句话主题 |
|---|---|
| [README.md](../50-guides/README.md) | 专题导航：动手改代码前先读 |
| [01-launch-flow.md](../50-guides/01-launch-flow.md) | 一次「点图标启动访客 App」的完整链路 |
| [02-hard-rules.md](../50-guides/02-hard-rules.md) | 改代码前必须知道的硬约束汇总 |
| [03-config-and-env.md](../50-guides/03-config-and-env.md) | `BOX_*` 环境变量与配置项总表 |

### 90-reference/ — 速查 / 索引（本目录）

| 文件 | 一句话主题 |
|---|---|
| [README.md](./README.md) | 本目录导航：3 篇 → 主题 → 何时查 |
| [01-directory-map.md](./01-directory-map.md) | 完整目录地图 + 源码规模 + 模块→源码→产物 |
| [02-glossary.md](./02-glossary.md) | 全项目术语表（六大主题分组） |
| [03-doc-index.md](./03-doc-index.md) | 本文：文档总索引 + 分角色阅读路径 |

---

## (2) 仓库既有设计文档

早期笔记与设计备忘，按需查证；层级到仓库根一律 `../../../`，到 `docs/` 用 `../../`。

| 文档 | 一句话主题 |
|---|---|
| [`doc/AboutLaunchApk2.md`](../../doc/AboutLaunchApk2.md) | 启动访客 App 的完整调用栈 |
| [`doc/AboutLaunchApk.md`](../../doc/AboutLaunchApk.md) | App 启动流程（ActivityStack 视角） |
| [`doc/Hooks_AboutBinder.md`](../../doc/Hooks_AboutBinder.md) | Binder 代理与 PackageManager native 签名问题排查 |
| [`doc/Hooks_About.md`](../../doc/Hooks_About.md) | Hook 框架早期笔记 |
| [`doc/plugin_ai.md`](../../doc/plugin_ai.md) | 插件系统需求与 `boxplugin.json` 示例 |
| [`doc/proxyX-readme.md`](../../doc/proxyX-readme.md) | `proxyX`（`BinderInvocationStubX`）说明 —— **已删除的类，本文仅存档** |
| [`doc/README_UESLESS.md`](../../doc/README_UESLESS.md) | 自述「没用的 readme」，历史占位 |
| [`doc/Server_manager-readme.md`](../../doc/Server_manager-readme.md) | 服务端 manager 设计（含 mermaid 图） |
| [`docs/link.md`](../../link.md) | Native link service 完整设计：架构/协议/身份解析/共享内存/生命周期/排查/限制 |
| [`Bcore/module.md`](../../../Bcore/module.md) | 模块依赖分层（已标注「以 build.gradle 为准」、`:main` 待实现层不存在） |
| [`Bcore/box-native/src/main/java/xin/micro/blackbox/client/native-README.md`](../../../Bcore/box-native/src/main/java/xin/micro/blackbox/client/native-README.md) | box-native Java 侧（`VMCore`）与 native 库入口说明 |
| [`Bcore/box-client/src/main/java/xin/micro/blackbox/client/stub/stub-readme.md`](../../../Bcore/box-client/src/main/java/xin/micro/blackbox/client/stub/stub-readme.md) | Stub 占位组件机制说明 |
| [`box-plugins/plugin-example/README.md`](../../../box-plugins/plugin-example/README.md) | 插件模板的目录结构、字段与打包说明 |
| [`AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md) | 知识库：根因、踩坑、硬规则、变更记录（各节见下表） |
| [`AGENTS.md`](../../../AGENTS.md) | 协作硬约束：只交付代码，不编译/运行/测试，日志由开发者手动发回 |
| [`DEVELOPER.md`](../../../DEVELOPER.md) | 两条必守：`PathRedirect.java` 与 `io/redirect.cpp` 同步；lsplant 只给插件用 |
| [`README.md`](../../../README.md) | 项目简介：黑盒 · BlackBox，克隆/免安装运行虚拟应用 |

### `AGENTS_MEMORY.md` 各节速查

| 节 | 一句话主题 |
|---|---|
| §1 项目是什么 | 定位 + 路径表 + 真实依赖 + 插件 Gradle 路径平铺约定 |
| §2 构建 / 协作约束 | 版本/SDK/Java/NDK、插件公共构建脚本、PCH 提速、`DEVELOPER.md` 两铁律 |
| §3 Java 侧 | 进程模型、`hook/` 类表、`java.lang.reflect.Proxy` CheckJNI 硬规则、Binder 编解码、插件 ABI |
| §4 native 侧 | preload 框架、`hook/` 后端、`io/` 重定向、`hide/` 视图、`syscall/`、`crc/`、`link/`、环境变量总表 |
| §5 已知风险 / TODO | legacy 代理迁移、未闭环崩溃、`InstallResult` 预留字段、栈预算等待办 |
| §6 无害日志噪音 | 别当 bug 查的正常日志 |
| §7 参考资料 / 环境 | 参考源码树、设备、proguard/R8 结构、两个易误判的仓库坑 |
| §8 变更记录 | 按版本/commit 记「改了什么 / 为什么」 |

---

## (3) 阅读路径建议

每条 3–5 篇，按顺序读。全局入口永远是 [docs/struct/README.md](../README.md)，
动手前先看 [50-guides/02-hard-rules.md](../50-guides/02-hard-rules.md)，
遇根因/踩坑回查 [`AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md)。

| 角色 | 阅读顺序 |
|---|---|
| **新人** | [00-overview/README.md](../00-overview/README.md) → [00-overview/02-architecture.md](../00-overview/02-architecture.md) → [00-overview/03-process-model.md](../00-overview/03-process-model.md) → [10-modules/README.md](../10-modules/README.md) → [50-guides/01-launch-flow.md](../50-guides/01-launch-flow.md) |
| **Java 框架开发** | [20-java/README.md](../20-java/README.md) → [20-java/03-hook-framework.md](../20-java/03-hook-framework.md) → [20-java/04-hook-proxies.md](../20-java/04-hook-proxies.md) → [50-guides/02-hard-rules.md](../50-guides/02-hard-rules.md) → [`AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md) §3 |
| **Native 开发** | [30-native/README.md](../30-native/README.md) → [30-native/01-overview.md](../30-native/01-overview.md) → [30-native/02-hook-backend.md](../30-native/02-hook-backend.md) → [30-native/03-io-redirect.md](../30-native/03-io-redirect.md) → [`docs/link.md`](../../link.md) |
| **插件作者** | [40-plugins/README.md](../40-plugins/README.md) → [20-java/06-plugin-system.md](../20-java/06-plugin-system.md) → [40-plugins/03-plugin-example.md](../40-plugins/03-plugin-example.md) → [`doc/plugin_ai.md`](../../doc/plugin_ai.md) → [`box-plugins/plugin-example/README.md`](../../../box-plugins/plugin-example/README.md) |
| **排障**（崩溃 / 检测 / 路径问题） | [50-guides/02-hard-rules.md](../50-guides/02-hard-rules.md) → [30-native/04-hide.md](../30-native/04-hide.md)（检测）→ [30-native/06-crc.md](../30-native/06-crc.md)（完整性检测）→ [30-native/03-io-redirect.md](../30-native/03-io-redirect.md)（路径）→ [`AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md) §5 / §8 |

> 崩溃先区分 Java 还是 native：Java 侧典型是 `java.lang.reflect.Proxy` 的 CheckJNI abort
> （§3.3），native 侧典型是 hook 后端 / svc 插桩 / hide 破坏性隐藏（§4、§8）。
> 路径问题先核对 `PathRedirect.java` 与 `io/redirect_map.cpp` 两份真源是否同步。

---

## 相关文件

- 本目录导航：[README.md](./README.md)；目录地图：[01-directory-map.md](./01-directory-map.md)；术语表：[02-glossary.md](./02-glossary.md)
- 全局导航：[docs/struct/README.md](../README.md)
- 硬约束：[50-guides/02-hard-rules.md](../50-guides/02-hard-rules.md)
- 知识库：[`AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md)
