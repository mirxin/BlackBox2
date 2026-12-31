# 黑盒 · BlackBox2

> A revival/rewrite of [BlackBox@nnjun]. This project is **not affiliated with** the original project.

BlackBox2 是一款虚拟引擎，可以在 Android 上克隆、运行虚拟应用，拥有免安装运行能力。\
理论支持 Android 11–16（arm64 only），仅在LineageOS - Android 16 上进行过测试

当前正在活跃维护 欢迎 Bug Report

目前为预览版，尚未充分测试。

---

## 前言

> 讨论: [Telegram @blackboxII](https://t.me/blackboxII)\
> 网站: [blackbox.micro.xin](https://blackbox.micro.xin/)（建设中）\
> 联系: blackbox@micro.xin\
> I deeply love freedom and open source, even this decaying world.\
> I ultimately decided to fully open-source this work and continue to maintain it.\
> **Please don't hurt me!**

---

## 介绍

BlackBox2 经历了完全的重生：**完全**重写、重构与解耦，引入了大量新技术，已经焕然一新。

### New Technology Part 1

- **InlineHook**：ShadowHook、DobbyHook
- **PLT/GOT Hook**：ByteHook、LSPLT
- **ArtHook**：LSPlant、DexKit
- **SO Symbol**：xDL

### New Technology Part 2

- **NativeBinderHook**：大幅强化兼容性与稳定性
- **Link System**：新的跨进程协调处理与进程管理（计划增加 shareMem 通信）
- **VMPreload**：通过 LD_Preload 与 Hook "fork exec" 等实现子进程及其派生进程的控制
- **NewNative**：支撑起了整个 IORedirect（虚拟文件系统）与全进程覆盖
- **RawSyscallHook**：(实验性) 支持扫描内存并Hook所有的syscall
- **NativeHider**：(实验性) so隐藏 class隐藏 隔离 甚至是crcbypass (不过大概率徒劳罢了)
- **PluginSystem**：事件驱动的插件系统 (建议利用此完成NonFree的部分)

And **Love**。

---

## 贡献指南

[DEVELOPER.md](DEVELOPER.md) ~~现在正是成为核心贡献者的好时机~~

---

## 致谢

- **原 BlackBox 项目**
- [LSPosed Team](https://github.com/LSPosed/)（LSPlant、LSPLT）
- [ByteDance Team](https://github.com/bytedance/)（ShadowHook、ByteHook）
- [DobbyHook](https://github.com/jmpews/Dobby)
- [DexKit](https://github.com/LuckyPray/DexKit)
- [xDL](https://github.com/hexhacking/xDL)

各第三方项目的许可证以其上游仓库为准，本项目在分发时保留其原始 LICENSE 文件。

---

## License

本项目主要采用 **LGPLv3**，实际为混合许可，具体以各代码文件头部声明为准。

| 目录 | 许可证 |
| --- | --- |
| `/app` | MIT |
| `/Bcore/box-client` | Mixed |
| `/Bcore/box-server` | Mixed |
| `/Bcore/box-native` | LGPLv3 |
| `/Bcore/box-share` | Mixed |

> 注意：各 hook backend 按原有协议开源。LSPlant 未作修改，其开源地址见 [LSPosed/LSPlant](https://github.com/LSPosed/LSPlant)。

### 附加

```
Copyright 2021 Milk()
Copyright 2025-2026 Micro(mail@micro.xin)
```

支持我们：为仓库点个 star 即可 : )

> 请遵守 LGPL-3.0 协议！
> 我没有能力维权，
> 我会伤心和委屈 :(

关于Xposed支持 已经独立为一个插件 又lsplant 支持 Xposed Api 89 稍后开源