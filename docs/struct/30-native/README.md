# 30-native · Native 层文档导航

> 本目录讲 `Bcore/box-native/src/main/jni/` 与宿主 `Bcore/src/main/jni/` 的 native 实现：LD_PRELOAD 注入、Hook 后端、路径重定向、反检测视图、syscall 插桩、CRC 对抗、native link 通道，以及 `libvmcore.so` 的 JNI 入口与 LSPlant 封装。属架构分层中的「Native 层」，与 Java 层（`../20-java/`）通过 `vmcore.cpp` 的 JNI 与 `link/` 的 socket 相连。

## 导航表

| 文档 | 主题 | 适合谁 |
|---|---|---|
| [01-overview.md](./01-overview.md) | Native 总览与 `preload.cpp` 入口：两平面分工、按 priority 注册、env 下发链、栈预算 | 第一次读 native 层的人；要搞清「为什么有些进程没有 java space」的人 |
| [02-hook-backend.md](./02-hook-backend.md) | `hook/` 机制层：`HookSlot` / `InstallOnce` / 后端分发器 / 三个后端 / `HookInstall` 与 `InlineOutcome` | 要装新 hook、改 HookSpec 表、排查「装不上 / 无限递归」的人 |
| [03-io-redirect.md](./03-io-redirect.md) | `io/` 路径重定向：100 条 libc 符号表、映射规则两份真源、`execve` 注入链 | 改路径映射、加 hook 符号、排查 `execve`/vfork/栈溢出的人 |
| [04-hide.md](./04-hide.md) | `hide/` 反检测视图层：`hide_policy` 8 位掩码、`map_hider` / `phdr_hider` / `memory_hider` / `fake_*` | 配置隐藏策略、理解「只改视图不碰真实内存」原则的人 |
| [05-syscall.md](./05-syscall.md) | `syscall/` 应用 SO 里的 `svc #0` 观察点：按消费者插桩、四道校验、加载时同步插桩 | 排查 AOB 扫描失败 / SIGSEGV、新增 svc 观察者的人 |
| [06-crc.md](./06-crc.md) | `crc/` 对抗 libc/art 完整性校验：磁盘侧为主、四通道、三缓冲镜像、8 个 svc 观察者 | 理解完整性检测对抗、判断 crc 是否该启用的人 |
| [07-link-channel.md](./07-link-channel.md) | `link/` native↔native 注册与互调（无 binder）：AF_UNIX 控制面 + 共享内存数据面 + 身份解析 | 改 link 协议、排查注册不上 / 800ms 超时 / fork 子进程漏注册的人 |
| [08-vmcore-and-lsplant.md](./08-vmcore-and-lsplant.md) | `vmcore.cpp` JNI 入口与 LSPlant 封装，以及两个 so 为什么分开 | 加 JNI native 方法、理解「lsplant 仅供插件」硬约束的人 |

## Native 层总览（ASCII）

三个产物 so 与 JNI 子目录的对应关系（`Bcore/box-native/src/main/jni/CMakeLists.txt`、宿主 `Bcore/src/main/jni/CMakeLists.txt`）：

```
产物                          加载方式                                 主要源码（相对仓库根）
─────────────────────────────────────────────────────────────────────────────────────────────
libvmpreload.so   全量注入访客原生进程（LD_PRELOAD；宿主从 DT_NEEDED 载入）
                  = BOX_HOOK_SOURCES    → Bcore/box-native/src/main/jni/hook/
                    BOX_IO_SOURCES      → Bcore/box-native/src/main/jni/io/
                    BOX_HIDE_SOURCES    → Bcore/box-native/src/main/jni/hide/
                    BOX_SYSCALL_SOURCES → Bcore/box-native/src/main/jni/syscall/
                    BOX_CRC_SOURCES     → Bcore/box-native/src/main/jni/crc/
                    BOX_LINK_SOURCES    → Bcore/box-native/src/main/jni/link/   （访客侧 + 两端共用）
                    BOX_PRELOAD_SOURCES → Bcore/box-native/src/main/jni/preload.cpp
                    + Dobby / bytehook::bytehook / shadowhook::shadowhook（无条件链接）

libvmcore.so      JNI 入口，只在有 ART 的访客进程由 Java System.loadLibrary("vmcore") 加载
                  = Bcore/box-native/src/main/jni/vmcore.cpp
                    + Bcore/box-native/src/main/jni/lsplant/{lsplant-loader,lsplant-helper,lsplant-bridge}.cpp
                  DT_NEEDED → libvmpreload.so（IO/hide/syscall/crc/link/preload 全部来自它，不重复编译）

libbmlink.so      宿主 :black link 服务端（Java System.loadLibrary("bmlink")）
                  = Bcore/src/main/jni/bmlink.cpp
                    + Bcore/src/main/jni/link/link_service.cpp + link_ancestry.cpp   ← service 侧
                    + ${BOX_NATIVE_JNI_DIR}/link/{link_registry,link_socket,link_shm}.cpp ← 两端共用
                  -Wl,-Bsymbolic 防与同进程 libvmpreload.so 的同名符号串味
```

各子目录在 `preload.cpp` 中的注册顺序（`register_builtin_modules()`，`run()` 按 priority 稳定排序后逐个调用）：

```
  hide=100  ── 先装 /proc/self/maps 行过滤，后面的模块才能看到隐藏后的视图
  io=200   ── 依赖 hide 已就绪的映射视图；100 条 libc 路径 hook
  syscall=300 ── 挂 vApp SO 加载监听，svc #0 插桩
  crc=400  ── 依赖 hide 的 read hook 与 io/syscall 的既有 hook 布局
                【当前是注释、默认不注册；见下方说明】
  link=500 ── 最后：接管 hide 的 maps 行过滤器（运行期下发隐藏名单），
              自己只起一条 AF_UNIX 后台连接线程，不阻塞前面几个模块
```

> **关于 crc 的当前状态（以源码为准）**：`Bcore/box-native/src/main/jni/preload.cpp:85` 的
> `// register_module("crc", &box::crc::preload_init, 400);` **当前仍是注释**（HEAD 里同样是注释），
> 因此 crc 子系统虽被完整编进 `libvmpreload.so`（`BOX_CRC_SOURCES` 7 个 .cpp 一个没少），
> **默认不初始化 / 不激活**。AGENTS_MEMORY.md §4.6 记为「当前已注册 / 已重新启用」，该知识库条目已过时、
> 落后于当前仓库 HEAD（6014a55 0.8.21）；§4.1 / §4.8 / §5.2 记「crc 是关的」才与源码一致。
> 若需启用，取消该行注释；启用前请以源码核对 §4.6。详见 [06-crc.md](./06-crc.md)。

> **关于 `Bcore/src/main/jni/link/` 的定位**：service 侧（`link_service.*` / `link_ancestry.*`）已按工作范围
> 从 box-native 移出，只编进宿主 `libbmlink.so`，不随 shim 进入访客进程（AGENTS_MEMORY.md §8「native link 按工作范围拆分目录」）。
> 两端共用的协议/传输/数据面/函数表与访客专属的 `link_client` / `link_hidden` 仍留在
> `Bcore/box-native/src/main/jni/link/`。详见 [07-link-channel.md](./07-link-channel.md)。

## 硬约束：CMake 源文件显式列举

`Bcore/box-native/src/main/jni/CMakeLists.txt` 用 7 组变量显式列出所有 `.cpp`：

| 变量 | 目录 |
|---|---|
| `BOX_HOOK_SOURCES` | `hook/`（分发器 + 三后端 + libc `Installer`） |
| `BOX_IO_SOURCES` | `io/`（24 个 .cpp） |
| `BOX_HIDE_SOURCES` | `hide/`（`hide_policy` 必须排最前，其它文件运行期查它） |
| `BOX_SYSCALL_SOURCES` | `syscall/`（`BinarySyscallFinder` → `syscall_scan` → `hooks/` → `syscall_hook`） |
| `BOX_CRC_SOURCES` | `crc/`（7 个 .cpp） |
| `BOX_LINK_SOURCES` | `link/`（访客侧 + 两端共用，不含 service 侧） |
| `BOX_PRELOAD_SOURCES` | `preload.cpp` |

**新增 `.cpp` 必须同步改 CMake 对应变量，否则链接期 undefined。** 这条没有 glob 自动收集兜底。

## 延伸阅读

- [10-modules/box-native.md](../10-modules/box-native.md) — 模块视角的构建与依赖
- [../../link.md](../../link.md) — Native link 完整版（架构图、协议表、身份解析三级、SPSC 环、生命周期、排查表）
- [../../new-native.md](../../new-native.md) — 把 link 提升为必须组件、exec 只传一个 vpid 的构想
- [../20-java/](../20-java/) — Java 层（Hook 系统服务、server、share 层）文档
- [../50-guides/](../50-guides/) — 硬规则、配置与环境变量
