# 01 · Native 总览与 preload 入口

> 本文讲 `Bcore/box-native/src/main/jni/preload.cpp`（通用 preload 入口）与整个 Native 层在架构中的位置：两个平面如何分工、模块按什么顺序装、配置靠什么下发、为什么 hook 里的栈要按几百 KB 算。代码地图以 `preload.cpp` 为主，涉及的子模块在 [03-io-redirect.md](./03-io-redirect.md) / [04-hide.md](./04-hide.md) 展开。

## 职责 / 定位：两个平面

BlackBox 的虚拟化分两个平面，**互不替代**：

| 平面 | 手段 | 覆盖对象 |
|---|---|---|
| Java 层 | Hook 系统服务（AMS/PMS 等 Stub）、Binder 编解码改写 | 有 ART 的访客 App 进程（Java space） |
| Native 层 | `LD_PRELOAD` 把 `libvmpreload.so` 注入访客**原生进程**，在 `main()` 之前改写 libc 调用与 `svc #0` 站点 | 访客 App 进程 + 它 `exec` / `fork` 出来的所有原生子进程 |

**「有些进程没有 java space」的含义**（`DEVELOPER.md` 硬事实）：native 用 `vmproload` 同时覆盖 **Android APP 与原生 ELF 的直接执行**。`ProcessBuilder` 起的 `ls -la /`、`sh`、`logcat`、`toybox` 这类进程是由 zygote fork + `execve` 出来的纯 native 进程，里面**没有 ART、没有 Java 对象、没有 `ClassLoader`**，只有 libc 和 linker。因此：

- 凡是依赖 ART 的机制（Java 层 Hook、`AIBinder_fromJavaBinder`、JNI `FindClass`）在这些进程里**根本不存在**；
- 这正是 native link 通道**不走 binder** 的根因 —— 服务端 `AIBinder*` 要么来自 ART（要 java space），要么来自 servicemanager add（应用域没有该 SELinux 权限），而 binder 句柄又不能经 `SCM_RIGHTS` 传递、fork 继承的 `/dev/binder` 因 `binder_proc` per-open 不可复用。详见 [07-link-channel.md](./07-link-channel.md)；
- 也是为什么 `libvmpreload.so` 必须能**独立**装进一个没有任何 Java/STL 依赖的进程：它自带 hook 后端、路径重定向、隐藏、syscall 插桩，全部在构造函数里跑完。

```
                 ┌──────────────────────── Java 平面（有 ART）────────────────────────┐
                 │  HookManager / *Stub → 系统服务 Binder → Java space                │
                 └───────────────────────────────────────────────────────────────────┘
宿主 exec ──────► ┌──────────────────────── Native 平面（LD_PRELOAD）─────────────────┐
LD_PRELOAD       │  libvmpreload.so .init → preload::run() → 各模块回调               │
libvmpreload.so  │  io(路径) / hide(视图) / syscall(svc) / link(socket) / crc         │
                 │  ✓ 不需 ART  ✓ 不需 Java  ✓ 纯 native 子进程也能装                  │
                 └───────────────────────────────────────────────────────────────────┘
```

## `preload.cpp`：模块注册表

### 文件 → 职责

| 文件 | 职责 |
|---|---|
| `Bcore/box-native/src/main/jni/preload.cpp` | 注册表（`ModuleEntry{name,callback,priority}`）、`register_module()` / `run()` / `is_enabled()`、`vm_preload_init()` 构造函数入口、`vm_preload_fini()` 诊断析构 |
| `Bcore/box-native/src/main/jni/preload.h` | `InitCallback` / `register_module()` / `run()` / `is_enabled()` 声明 |
| `Bcore/box-native/src/main/jni/hook/hook_once.h` | `InstallOnce`（`begin()`/`finish()`/`done()`/`started()`）—— `run()` 的 `has_run()` 门闩语义来源 |
| `Bcore/box-native/src/main/jni/io/exec_env.cpp` | `build_exec_env(ExecEnvRequest)`：构造下发给子孙进程的 envp |
| `Bcore/box-native/src/main/jni/io/hooks_exec.cpp` | `hooked_execve()`：把 `libvmpreload.so` 与新 env 注入 `execve` |

### `register_builtin_modules()` — 按 priority 注册

`register_builtin_modules()`（`preload.cpp`，任务 brief 记作 `:70`，当前源码在 `:74`）用 `std::call_once` 注册内置模块，**priority 越小越先执行**：

| priority | 模块 | 回调 | 为什么是这个位置 |
|---|---|---|---|
| 0 | `link` | `box::link::preload_init` | **最前**：必须组件。凭 `BOX_VPID` 向 :black 注册并阻塞到 clientconfig + 框架名单（`box::config` 的五份表）下发为止，之后的 hide / io / syscall 才能查到正确的名单；写 `set_maps_line_filter` / `set_extra_disguise_matcher` 只是写原子槽，hide 之后无论何时装 read hook 都认这份 |
| 100 | `hide` | `box::hide::preload_init` | 先装 `/proc/self/maps` 行过滤，之后的 io / syscall 才能看到隐藏后的映射视图；要处理的库名查 `box::config` |
| 200 | `io` | `box::io::preload_init` | 依赖 hide 已就绪的映射视图；装 100 条 libc 路径 hook；exec 解包清单查 `box::config` 的 shim 表 |
| 300 | `syscall` | `box::syscall_hook::preload_init` | 挂 vApp SO 加载监听与 `svc #0` 插桩 |
| 400 | `crc` | `box::crc::preload_init` | 依赖 hide 的 `read` hook（挂 read sink）与 io/syscall 的既有 hook 布局；**该行当前是注释、默认不注册** |

**crc 的当前状态（以源码为准，AGENTS_MEMORY.md §4.6 已过时）**：`crc=400` 的注册行当前在
`Bcore/box-native/src/main/jni/preload.cpp:85` 是 **注释状态**，且 HEAD 里同样是注释：

```cpp
// register_module("crc", &box::crc::preload_init, 400);
```

即 crc 子系统完整存在、被编进 `libvmpreload.so`（`BOX_CRC_SOURCES` 7 个 .cpp 一个没少），但**默认不注册 / 不初始化 / 不激活**。AGENTS_MEMORY.md §4.6 记为「当前已注册 / 已重新启用」，该知识库条目已落后于当前仓库 HEAD（6014a55 0.8.21）；§4.1 / §4.8 / §5.2 记「crc 是关的」才与源码一致。若需启用，取消该行注释；**启用前请以源码核对 §4.6**。详见 [06-crc.md](./06-crc.md)。

> 历史上 `hide` 那行曾挂 `//会有严重问题`，说的是**旧版 hide 无条件改写内存视图**（相邻 VMA 合并 + 内存段换匿名页 + 整条删模块）；该注释已随 §4.4 的策略层重构删除。现在 hide 由 `hide_policy` 门控，默认不含那三项破坏性能力，见 [04-hide.md](./04-hide.md)。

### `run()` — 幂等 + 稳定排序

`run()`（brief 记 `:92`，当前源码 `:102`）：

1. `register_builtin_modules()` 先跑（`std::call_once`）；
2. `has_run()`（brief 记 `:60`，当前源码 `:61`）保护：已执行过就 `LOGD("preload: already executed; skip")` 返回 0 —— `InstallOnce` 语义，允许「正在安装」与「已完成」区分，安装期重入不会像 `std::call_once` 那样死锁；
3. 拷一份 registry 快照，`std::stable_sort` 按 `priority` 升序；
4. 打后端配置行 `box::hook::log_backend_config()`，再做 `box::hook::prepare()`（PLT 腿提前拉起）；
5. 逐个 `module.callback()`，返回执行数量。

### 入口 `vm_preload_init()` — 唯一门控

`vm_preload_init()`（brief 记 `:160`，当前源码 `:170`）是 `extern "C" __attribute__((constructor))`，在 `main()` 之前运行：

```cpp
extern "C" __attribute__((constructor)) void vm_preload_init() {
    if (!box::preload::is_enabled()) return;
    box::preload::run();
}
```

- **只由 `BOX_VM_PRELOAD=1` 门控**：`is_enabled()`（brief 记 `:146`，当前源码 `:156`）只读 `getenv("BOX_VM_PRELOAD")` 并比对 `"1"`，不读第二个变量。
- ⚠️ `preload.h:32` 的注释仍写「同时兼容旧的 `BOX_IO_GUEST=1`」，但 `is_enabled()` **已经不读它了** —— 这是**过期注释**，别照它排查。
- 早期还有 `quit`（终止广播接收者）与 `fatal`（致命信号接管）两个「无条件安装、不受门控」的特例，已在 `0.7.66` / `0.7.80-W` 删除；注释里关于「quit 必须无条件安装」的描述同属历史遗留。
- 宿主进程也执行这个构造函数（它也是被 `System.loadLibrary` 加载的），但宿主不设 `BOX_VM_PRELOAD`，于是直接返回，改由 JNI 入口 `VMCore.initPreload()` 显式调 `run()`。

### registry / mutex 放堆上且永不析构

`registry_mutex()` / `registry()`（`preload.cpp:51` / `:56`）都用 `static T *p = new T()`，静态指针本身不参与析构。原因：本库被 `LD_PRELOAD` 进访客进程后，`__cxa_finalize` 在 fork 出的父子进程里**各跑一遍**会触发 bionic FORTIFY：

```
pthread_mutex_destroy called on a destroyed mutex
```

→ 访客进程 SIGABRT、**退出码 134**（Termux bootstrap 第二阶段因此判失败）。泄漏一个 mutex / vector 可忽略。`vm_preload_fini()` 只是打 `count` 诊断日志，用来区分「同一 pid 跑了两遍 fini」还是「互斥锁属于别的 DSO」。

## env 下发链：让子孙进程重新跑一遍构造函数

`LD_PRELOAD` 只作用于当前进程镜像；`execve` 之后是全新镜像，宿主的 hook 全部消失。因此 `io/hooks_exec.cpp` 的 `hooked_execve()` 必须在 `exec` 前把 `libvmpreload.so` 与新 env 一起注入，形成链式覆盖。

| 环节 | 文件 / 符号 | 内容 |
|---|---|---|
| 注入 shim | `io/exec_shim.cpp` `resolve_guest_shim()` | 定位或从 APK 解包 `libvmpreload.so`，产出 `ShimPaths{library,directory}`；`DT_RUNPATH` → `LD_LIBRARY_PATH` |
| 构造 envp | `io/exec_env.cpp` `build_exec_env(ExecEnvRequest)` | 见下 |
| 丢弃旧值 | `io/exec_env.cpp` | 旧 `BOX_IO_*` / `BOX_VM_*` / `BOX_HIDE_*` 一律丢弃（bionic `getenv` 取**第一个**匹配项，不丢旧值会盖住新值） |

`build_exec_env()` 下发的条目（实际已精简，见 `03-config-and-env.md` §2.2）：

```
BOX_VPID=<n>                         唯一引导变量，子进程凭它向 link service 取回 clientconfig
BOX_IO_INTERNAL_PREFIX / BOX_IO_EXTERNAL_PREFIX / BOX_IO_USER_ID / BOX_IO_HOST_PACKAGE
                                       4 项重定向配置（仍由 exec 下发 / 宿主 JNI 写入）
LD_LIBRARY_PATH                      shim 目录 + 调用方原有路径的映射
LD_PRELOAD                           libvmpreload.so（+ 调用方原有 preload 映射）
```

> 历史上下发过 `BOX_VM_PRELOAD`、`BOX_HIDE_FEATURES`（hide 策略沿 exec 链继承）等约 10 项；现已改为只下发 `BOX_VPID`，其余配置由 link service 按 vpid 下发，hide 策略改由 JNI `setHideFeatures` 控制。

`build_exec_env()` 返回 `nullptr` 表示溢出 / 不可用，调用方沿用原 envp 并记一条 `env-overflow` 轨迹。注意 [../../new-native.md](../../new-native.md) 记着一个方向性调整：把 link 提升为必须组件后，`exec_env.cpp` 构造 `LD_PRELOAD` 只传一个 vpid、PRELOAD 正式开始时直接向 service 注册并传 vpid、由 service 发放 clientconfig —— 即以 socket 注册取代成堆环境变量传参。

## 硬约束 / 陷阱：栈预算（§5.4）

**hook 里的栈按几百 KB 算，不按 8MB。** 访客**任意线程**都可能进 hook：Kotlin 协程 worker（默认线程栈 1MB 级以下）、Binder 线程、`Runtime.exec` 的 **vfork 子进程直接复用调用线程栈**。

- 教训：`io/hooks_exec.cpp` 曾在函数里声明 ≈90KB 定长数组，在 `DefaultDispatcher-worker` 上撞 guard page 崩 `SEGV_ACCERR`（`x29-sp = 0x15a30 = 88,624 B`，故障地址 `sp+0x120`）。
- 新写 hook 时：大缓冲放 `.bss`（配**原子单飞**标志；⚠️ vfork 子进程与父进程共享地址空间，不能用会把父线程一起卡死的锁），或用 `char (&x)[N] = g_scratch.x;` 引用数组别名保持 `sizeof`。
- 当前残留：**已清零**。`normalize_path_in_place`（`io/io_util.h`）改真正原地算法，`apply_redirect_into`（`io/redirect.cpp`）把结果直接写调用方 `out`，两者合计省约 8KB/hook 调用。
- **`0.8.4-W` 起 io/syscall 里剩余的大栈缓冲全部改成 `thread_local`**（不是 `.bss` + 单飞）：`io/redirect.cpp`（`resolved`/`mapped`）、`io/path_util.cpp`（`ResolveScratch`、`fallback_realpath` 的 `absolute`）、`io/hooks_cwd.cpp` / `hooks_link.cpp` / `hooks_perm.cpp` / `hooks_temp.cpp`（`TemplateScratch`）/ `hooks_exec.cpp`（`trace_path`/`line`）、`syscall/syscall_hook.cpp`、`syscall/syscall_scan.cpp`。理由：①这些函数都不重入；②vfork 子进程与调用线程共享 TLS，但父进程此时被挂起，不存在并发写；③不引入新锁（锁在 vfork 里会把父进程一起卡死）。唯一需要运行时防重入的是 `io/hooks_temp.cpp`：`TemplateScratch::in_use` 为真时直接放弃映射、透传原模板（语义损失 = 那次临时文件不虚拟化，不会崩）。
- `ArgvScratch`（`hooks_exec.cpp`）与 `EnvScratch`（`exec_env.cpp`，约 60KB）是全局 `.bss` + 原子单飞，因为 `hooked_execve` 要跨 vfork 语义。

**一句话**：在 hook 里看到 `[PATH_MAX]`、`char buf[65536]`、`std::string` 拼接链都要警惕；大对象去 `.bss`/`thread_local`，路径映射走 `PathArena` 线程局部槽池（见 [03-io-redirect.md](./03-io-redirect.md)）。

## 延伸阅读

- [03-io-redirect.md](./03-io-redirect.md) — `io/` 装表、映射规则、`execve` 注入链细节
- [04-hide.md](./04-hide.md) — hide 策略层与「只改视图」总原则
- [07-link-channel.md](./07-link-channel.md) — 为什么无 binder、socket 注册取代环境变量
- [../50-guides/03-config-and-env.md](../50-guides/03-config-and-env.md) — 全部 `BOX_*` 环境变量（`BOX_VM_PRELOAD` / `BOX_HIDE_*` / `BOX_IO_*` 等）
- [../50-guides/02-hard-rules.md](../50-guides/02-hard-rules.md) — 硬规则汇总
- [../../../DEVELOPER.md](../../../DEVELOPER.md) — 「有些进程里没有 java space」「lsplant 仅供插件」原文
