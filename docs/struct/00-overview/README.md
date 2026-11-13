# 00-overview · 全局概览（目录导航）

> 本目录是 `docs/struct/` 的「第一站」：用四篇文档回答 BlackBox 是什么、怎么分层、
> 有哪些进程、怎么构建。**不深入任何一层的实现细节**，细节交给后续目录。
> 上层导航 hub 见 [`docs/struct/README.md`](../README.md)。

## 职责 / 定位

`00-overview/` 提供全仓共享的「公共上下文」。后面的 `10-modules/`、`20-java/`、`30-native/`
默认读者已经看过这里的分层与进程模型，因此先读本目录能省去大量重复解释。

## 本目录文档（4 篇）

| 文件 | 主题 | 适合谁 |
|---|---|---|
| [01-project.md](./01-project.md) | 项目定位、宿主包名 / namespace / SDK 与语言版本、技术栈总表、核心能力清单 | 第一次接触本项目的人 |
| [02-architecture.md](./02-architecture.md) | 分层架构图、每层职责、真实 Gradle 依赖表、Java 与 Native 两大平面分工、三个 `.so` 产物 | 想知道「代码怎么分层、谁依赖谁」 |
| [03-process-model.md](./03-process-model.md) | `ProcessType` 三类进程、`ProcessCore` 判据、`BlackBoxCore.doAttachBaseContext()` 初始化顺序、进程 / 时序图 | 调启动链路、排查多进程问题 |
| [04-build-and-deps.md](./04-build-and-deps.md) | 10 个 Gradle 模块、根版本常量、仓库与构建开关、各模块 `buildFeatures`、prefab 依赖、产物形态、native 构建坑 | 配环境、加模块 / 加 `.cpp` / 改依赖前 |

## 先读哪篇

- **所有人**：先 [01-project.md](./01-project.md) 建立整体印象，再 [02-architecture.md](./02-architecture.md)
  看分层与依赖 —— 这两篇是后面所有文档的公共上下文，建议顺序读，不要跳。
- **要改 Java / Framework 层**：接着读 [03-process-model.md](./03-process-model.md)，
  然后进 [../20-java/README.md](../20-java/README.md)（框架入口、服务端、Hook 框架、Stub、插件 ABI）。
- **要改 Native 层**：[02-architecture.md](./02-architecture.md) 的「两大平面」+
  [03-process-model.md](./03-process-model.md) 的「没有 java space 的进程」是前置，
  再进 [../30-native/README.md](../30-native/README.md)（preload / io / hide / syscall / link）。
- **只想把项目跑起来 / 加模块**：直接看 [04-build-and-deps.md](./04-build-and-deps.md)，
  配合 [../10-modules/README.md](../10-modules/README.md) 逐模块定位代码。
- **写插件**：[04-build-and-deps.md](./04-build-and-deps.md) 的「产物形态」+
  [../40-plugins/README.md](../40-plugins/README.md)。
- **动手改代码前**：务必先过 [../50-guides/02-hard-rules.md](../50-guides/02-hard-rules.md)
  的硬约束（只交付代码不编译 / 不测试、`PathRedirect.java` 与 `io/redirect.cpp` 逻辑必须同步、
  主项目内禁用 lsplant 等）。

## 延伸阅读

| 链接 | 内容 |
|---|---|
| [../README.md](../README.md) | 全局导航 hub（目录总表 + 快速入口） |
| [../10-modules/README.md](../10-modules/README.md) | 逐 Gradle 模块代码地图 |
| [../20-java/README.md](../20-java/README.md) | Java 层专题 |
| [../30-native/README.md](../30-native/README.md) | Native 层专题 |
| [../40-plugins/README.md](../40-plugins/README.md) | 插件体系与四个内置插件 |
| [../50-guides/README.md](../50-guides/README.md) | 跨层专题：启动链路、硬规则、环境变量 |
| [../90-reference/README.md](../90-reference/README.md) | 目录地图、术语表、文档索引 |
| [../../../README.md](../../../README.md) | 仓库根 `README.md`（项目简介 / License） |
| [../../../Bcore/module.md](../../../Bcore/module.md) | 模块依赖分层（含「以 build.gradle 为准」说明） |
| [../../../AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md) | 系统级知识库：根因、踩坑、硬规则、变更记录 |
