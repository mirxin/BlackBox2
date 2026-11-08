# 50-guides 跨层专题

本目录是「动手改代码前必读」的跨层专题文档集合：把分散在 Java 层、Native 层、构建配置里的端到端链路和全项目硬约束收束到一起，供开发者在真正下笔改代码之前通读。它与按模块/分层铺开的 [00-overview](../00-overview/README.md)、[20-java](../20-java/README.md)、[30-native](../30-native/README.md) 互补——后者讲「有什么」，本目录讲「改之前必须知道什么」。

## 职责 / 定位

- **定位**：跨层专题（end-to-end 链路、全项目约束、配置总表），而非单模块的 API 参考。
- **读者**：准备修改启动链路、Hook 框架、插件、Native 引擎、构建脚本的开发者；排查「为什么崩 / 为什么改一边没生效」的人。
- **优先级**：本目录的 [02-hard-rules.md](./02-hard-rules.md) 是**全项目最重要的约束清单**，最重要、最不可违背的规则都集中在那里，建议最先读、反复查。

## 关键内容

| 文档 | 主题 | 适合谁 | 何时读 |
|---|---|---|---|
| [01-launch-flow.md](./01-launch-flow.md) | 一次 `launchApk` 从宿主 Main 进程到 `:black` 再到 `:pN` 的跨层端到端启动链路，含 `BClient.initProcess` 唯一调用点、Stub 组件存在的原因、ASCII 时序图与关键符号速查表 | 改 Activity/进程启动、Stub 组件、ClientConfig、Hook 安装、Application 绑定的开发者；排查「启动白屏 / ClientConfig 为 null / 进程没起来」的人 | 第一次接触启动链路；要动 `ActivityStack` / `BProcessManager` / `BClient` / `StubContentProvider` 之前 |
| [02-hard-rules.md](./02-hard-rules.md) | 全项目「必须 / 禁止」硬约束清单（交付、DEVELOPER 三条、Java Proxy、插件三铁律、构建、Native 运行期铁律、已知风险速查），逐条给原因与违反后果 | **所有**要提交代码的开发者，尤其是改 Hook/Proxy、插件、native、CMake、R8、路径映射的人 | **动手改任何代码之前必读**；Code Review 前对照；遇到 SIGABRT / SIGSEGV / SIGBUS / 闪退按图索骥 |
| [03-config-and-env.md](./03-config-and-env.md) | 构建期配置（gradle.properties、settings.gradle、buildFeatures 矩阵、R8 规则）+ 运行期 22 个 `BOX_*` 环境变量总表 + hide 策略 spec 语法 + exec 链继承 + 运行期其它开关 | 改构建脚本、混淆、hide 策略、环境变量下发、execve 继承、link 通道的开发者；做 A/B 开关调试的人 | 改 `*.gradle` / `*.pro` / `exec_env.cpp` / `hide_policy.cpp` 之前；查某个环境变量作用时 |

三篇的关系：**01 讲「链路怎么跑」，02 讲「哪些线不能碰」，03 讲「有哪些开关可调」**。01 与 02 偏约束，03 偏配置；改代码前先过 02，再按改动面查 01 或 03。

## 相关文件 / 延伸阅读

- 本目录：[01-launch-flow.md](./01-launch-flow.md)、[02-hard-rules.md](./02-hard-rules.md)、[03-config-and-env.md](./03-config-and-env.md)
- 分层导航：[总导航 docs/struct/README.md](../README.md)、[00-overview](../00-overview/README.md)、[20-java](../20-java/README.md)、[30-native](../30-native/README.md)
- 仓库根既有文档：doc/AboutLaunchApk2.md（[../../../doc/AboutLaunchApk2.md](../../../doc/AboutLaunchApk2.md)）、doc/AboutLaunchApk.md（[../../../doc/AboutLaunchApk.md](../../../doc/AboutLaunchApk.md)）、AGENTS_MEMORY.md（[../../../AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md)）、DEVELOPER.md（[../../../DEVELOPER.md](../../../DEVELOPER.md)）、gradle.properties（[../../../gradle.properties](../../../gradle.properties)）、docs/new-native.md（[../../new-native.md](../../new-native.md)）、docs/link.md（[../../link.md](../../link.md)）
