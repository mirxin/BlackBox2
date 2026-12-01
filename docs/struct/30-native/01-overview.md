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
LD_PRELOAD       │  libvmpreload.so .init → Preload::run() → 各模块回调               │
libvmpreload.so  │  io(路径) / hide(视图) / syscall(svc) / link(socket) / crc         │
                 │  ✓ 不需 ART  ✓ 不需 Java  ✓ 纯 native 子进程也能装                  │
                 └───────────────────────────────────────────────────────────────────┘
```

## `preload.cpp`：模块注册表

### 文件 → 职责

| 文件 | 职责 |
|---|---|
| `Bcore/box-native/src/main/jni/preload.cpp` | 注册表（匿名命名空间的 `ModuleEntry{name,callback,priority}`、`registry_mutex()` / `registry()` / `has_run()` / `sort_by_priority()` / `register_builtin_modules()`）、`Preload::register_module()` / `Preload::run()` / `Preload::is_enabled()`、`vm_preload_init()` 构造函数入口 |
| `Bcore/box-native/src/main/jni/preload.h` | `class box::Preload`：`using InitCallback = void (*)()`、`register_module(const char*, InitCallback, int priority = 100)`、`run()`、`is_enabled()` |
| `Bcore/box-native/src/main/jni/hook/hook.h` | `Hook::Once`（`begin()`/`finish()`/`kIdle`/`kInstalling`/`kDone`）—— `run()` 的幂等语义参照它；头里没有单独的 `hook_once.h` |
| `Bcore/box-native/src/main/jni/exec/exec_env.cpp` | `Exec::build_exec_env(ExecEnvRequest)`：构造下发给子孙进程的 envp |
| `Bcore/box-native/src/main/jni/exec/hooks_exec.cpp` | `Io::hooked_execve()`：把 `libvmpreload.so` 与新 env 注入 `execve`（声明留在 `io/io.h`，实现已拆进 `exec/`） |

### `register_builtin_modules()` — 按 priority 注册

`register_builtin_modules()`（`preload.cpp:41`，普通函数，**没有 `std::call_once`** —— 幂等由 `run()` 里的 `has_run()` 门闩保证）注册内置模块，**priority 越小越先执行**：

| priority | 模块 | 回调 | 为什么是这个位置 |
|---|---|---|---|
| 0 | `link` | `Link::preload_init` | **最前**：必须组件。凭 `BOX_VPID` 向 :black 注册并阻塞到 clientconfig + 框架名单（`box::Config` 的四份表）下发为止，之后的 hide / io / syscall 才能查到正确的名单；写 `set_maps_line_filter` / `set_extra_disguise_matcher` 只是写原子槽，hide 之后无论何时装 read hook 都认这份 |
| 100 | `hide` | `Hide::preload_init` | 先装 `/proc/self/maps` 行过滤，之后的 io / syscall 才能看到隐藏后的映射视图；要处理的库名查 `box::Config` |
| 200 | `io` | `Io::preload_init` | 依赖 hide 已就绪的映射视图；装 100 条 libc 路径 hook；exec 解包清单查 `box::Config` 的 shim 表 |
| 300 | `syscall` | `Syscall::preload_init` | 挂 vApp SO 加载监听与 `svc #0` 插桩 |

**`crc` 根本没有注册行**（不是注释、是彻底不存在）：`register_builtin_modules()` 只注册上面四个模块。crc 子系统完整存在、被编进 `libvmpreload.so`（`BOX_CRC_SOURCES` 的 7 个 `.cpp` 一个没少，`Crc::preload_init()` 也实现好了），但**默认不注册 / 不初始化 / 不激活**。要启用就在 `register_builtin_modules()` 里加一行 `Preload::register_module("crc", &Crc::preload_init, 400);`（400 是最合适的优先级：它依赖 hide 的 `read` hook 与 io/syscall 的既有 hook 布局）。详见 [06-crc.md](./06-crc.md)。

> 历史上 `hide` 那行曾挂 `//会有严重问题`，说的是**旧版 hide 无条件改写内存视图**（相邻 VMA 合并 + 内存段换匿名页 + 整条删模块）。该注释连同那三项破坏性能力一起被删除 —— 现在 hide 是固定的编译期能力集合、没有策略层，见 [04-hide.md](./04-hide.md)。

### `run()` — 幂等 + 稳定排序

`Preload::run()`（`preload.cpp:74`）：

1. `register_builtin_modules()` 先跑（普通函数，随时可重入，重复注册只是往 registry 里多加几条）；
2. `has_run()`（`preload.cpp:35`）保护，且在 `registry_mutex()` 锁内检查并置位：已执行过就 `LOGD("preload: already executed; skip")` 返回 0 —— 语义上允许「正在安装」与「已完成」区分，安装期重入不会像 `std::call_once` 那样死锁；
3. 拷一份 registry 快照（锁外使用），`sort_by_priority()` 按 `priority` 升序 —— **手写插入排序**，不是 `std::stable_sort`（本次重构把 STL 算法全去掉了；模块数只有个位数，插入排序既稳定又零分配）；
4. 打 `LOGI("preload: running %zu module(s) in pid %d")`，再做 `Hook::log_config()` + `Hook::prepare()`；`prepare()` 返回 false 只 `LOGW("preload: PLT hook backend unavailable; inline backend (%s) only")`，不中断；
5. 逐个 `module.callback()`（每个之前打一条 `LOGI` 带 name/priority），返回执行数量。

### 入口 `vm_preload_init()` — 唯一门控

`vm_preload_init()`（`preload.cpp:117`）是 `extern "C" __attribute__((constructor))`，在 `main()` 之前运行：

```cpp
extern "C" __attribute__((constructor)) void vm_preload_init() {
    if (!box::Preload::is_enabled()) return;
    box::Preload::run();
}
```

- **只由 `BOX_VPID` 门控**：`Preload::is_enabled()`（`preload.cpp:105`）只读 `getenv(kVpidEnvName)`（`vm_vpid.h` 的 `inline constexpr const char *kVpidEnvName = "BOX_VPID";`）并 `strtol` 判定 `>= 0`，不读第二个变量。**这不是「运行期开关」**，而是「本进程是否被 exec 注入过引导变量」的环境判据 —— 代码里没有提供任何 API 去改它。
- 早期还有 `quit`（终止广播接收者）与 `fatal`（致命信号接管）两个「无条件安装、不受门控」的特例，已在 `0.7.66` / `0.7.80-W` 删除；注释里关于「quit 必须无条件安装」的描述同属历史遗留。
- 宿主进程也执行这个构造函数（它也是被 `System.loadLibrary` 加载的），但宿主环境里没有 `BOX_VPID`，于是直接返回，改由 JNI 入口 `VMCore.native_initPreload()` 显式调 `Preload::run()`。

### registry / mutex 放堆上且永不析构

`registry_mutex()`（`preload.cpp:25`）/ `registry()`（`:30`）都用 `static T *p = new T()`，静态指针本身不参与析构。原因：本库被 `LD_PRELOAD` 进访客进程后，`__cxa_finalize` 在 fork 出的父子进程里**各跑一遍**会触发 bionic FORTIFY：

```
pthread_mutex_destroy called on a destroyed mutex
```

→ 访客进程 SIGABRT、**退出码 134**（Termux bootstrap 第二阶段因此判失败）。泄漏一个 mutex / vector 可忽略。现在**没有 `vm_preload_fini()` 析构函数**（本次重构已删除）：既然注册表永不析构，也没有需要在退出时打的诊断，`count` 那段 fini 日志一并去掉了 —— 排查「同一 pid 跑了两遍」改看 `LOGD("preload: already executed; skip")`。

## env 下发链：让子孙进程重新跑一遍构造函数

`LD_PRELOAD` 只作用于当前进程镜像；`execve` 之后是全新镜像，宿主的 hook 全部消失。因此 `exec/hooks_exec.cpp` 的 `Io::hooked_execve()` 必须在 `exec` 前把 `libvmpreload.so` 与新 env 一起注入，形成链式覆盖。

| 环节 | 文件 / 符号 | 内容 |
|---|---|---|
| 注入 shim | `exec/exec_shim.cpp` 的 `Exec::resolve_guest_shim()` | 定位或从 APK 解包 `libvmpreload.so`，产出 `Exec::ShimPaths{library,directory}`；`DT_RUNPATH` → `LD_LIBRARY_PATH` |
| 构造 envp | `exec/exec_env.cpp` 的 `Exec::build_exec_env(ExecEnvRequest)` | 见下 |
| 丢弃旧值 | `exec/exec_env.cpp`（`entry_name_is`） | 旧 `BOX_VPID` 丢弃（bionic `getenv` 取**第一个**匹配项，不丢旧值会盖住新值） |

`build_exec_env()` 下发的条目（实际已精简，见 `03-config-and-env.md` §2.2）：

```
BOX_VPID=<n>                         唯一引导变量（父进程的 vpid），子进程凭它注册并取回 clientconfig
LD_LIBRARY_PATH                      shim 目录 + 调用方原有路径的映射
LD_PRELOAD                           libvmpreload.so（+ 调用方原有 preload 映射）
```

> 目录前缀 / user id / 宿主包名 / 身份 / 隐藏名单一律由 link service 按 vpid 下发 —— **没有 hide 策略可下发**（见 [04-hide.md](./04-hide.md)）。

`build_exec_env()` 返回 `nullptr` 表示溢出 / 不可用，调用方沿用原 envp 并记一条 `env-overflow` 轨迹。exec 链上只剩 `BOX_VPID` 一个整数，socket 注册取代了历史上成堆的环境变量传参。

## 硬约束 / 陷阱：栈预算（§5.4）

**hook 里的栈按几百 KB 算，不按 8MB。** 访客**任意线程**都可能进 hook：Kotlin 协程 worker（默认线程栈 1MB 级以下）、Binder 线程、`Runtime.exec` 的 **vfork 子进程直接复用调用线程栈**。

- 教训：`exec/hooks_exec.cpp` 曾在函数里声明 ≈90KB 定长数组，在 `DefaultDispatcher-worker` 上撞 guard page 崩 `SEGV_ACCERR`（`x29-sp = 0x15a30 = 88,624 B`，故障地址 `sp+0x120`）。
- 新写 hook 时：大缓冲放 `.bss`（配**原子单飞**标志；⚠️ vfork 子进程与父进程共享地址空间，不能用会把父线程一起卡死的锁），或用 `char (&x)[N] = g_scratch.x;` 引用数组别名保持 `sizeof`。
- 当前残留：**已清零**。`Util::normalize_path_in_place`（`common/util.h`，header-only 全内联实现）改真正原地算法，`Io::apply_redirect_into`（`io/redirect.cpp:159`）把结果直接写调用方 `out`，两者合计省约 8KB/hook 调用。
- **`0.8.4-W` 起 io/syscall/exec 里剩余的大栈缓冲全部改成 `thread_local`**（不是 `.bss` + 单飞）：`io/redirect.cpp`（`resolved` :83 / `mapped` :150）、`io/path_util.cpp`（`ResolveScratch` :33、`fallback_realpath` 的 `absolute` :152）、`io/hooks_cwd.cpp` :19、`io/hooks_link.cpp` :23-24、`io/hooks_perm.cpp` :55、`io/hooks_temp.cpp`（`TemplateScratch` :29）、`exec/hooks_exec.cpp`（`trace_path` :58 / `line` :81）、`syscall/syscall_hook.cpp` :113、`syscall/syscall_scan.cpp` :574/:698/:726/:1061、`syscall/mprotect.cpp` :24。理由：①这些函数都不重入；②vfork 子进程与调用线程共享 TLS，但父进程此时被挂起，不存在并发写；③不引入新锁（锁在 vfork 里会把父进程一起卡死）。唯一需要运行时防重入的是 `io/hooks_temp.cpp`：`TemplateScratch::in_use` 为真时直接放弃映射、透传原模板（语义损失 = 那次临时文件不虚拟化，不会崩）。
- `ArgvScratch`（`exec/hooks_exec.cpp:32`）与 `EnvScratch`（`exec/exec_env.cpp:21`，约 60KB）是全局 `.bss` + 原子单飞（`g_argv_busy`），因为 `Io::hooked_execve` 要跨 vfork 语义。

**一句话**：在 hook 里看到 `[PATH_MAX]`、`char buf[65536]`、`std::string` 拼接链都要警惕；大对象去 `.bss`/`thread_local`，路径映射走 `PathArena` 线程局部槽池（见 [03-io-redirect.md](./03-io-redirect.md)）。

## 延伸阅读

- [03-io-redirect.md](./03-io-redirect.md) — `io/` 装表、映射规则、exec 注入链细节
- [04-hide.md](./04-hide.md) — 「只改视图」总原则与编译期能力集合
- [07-link-channel.md](./07-link-channel.md) — 为什么无 binder、socket 注册取代环境变量
- [../50-guides/03-config-and-env.md](../50-guides/03-config-and-env.md) — 唯一的 `BOX_VPID` 与「配置一律走 clientconfig」
- [../50-guides/02-hard-rules.md](../50-guides/02-hard-rules.md) — 硬规则汇总
- [../../../DEVELOPER.md](../../../DEVELOPER.md) — 「有些进程里没有 java space」「lsplant 仅供插件」原文
