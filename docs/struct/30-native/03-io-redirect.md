# 03 · 路径重定向（`io/`）

> 本文讲 `Bcore/box-native/src/main/jni/io/`：Native 层最核心、体量最大的业务模块 —— hook 掉 libc 里所有接收路径参数的 IO 函数，在参数下发内核之前把访客逻辑路径映射成宿主真实路径（或反过来）。它是「让访客以为自己有一套文件系统」的落地实现。

## 职责 / 定位

- **规模**：24 个 `.cpp` + 16 个 `.h`，一张表覆盖 **100 个 libc 符号**。
- **入口**：`io/io_hook.h` 声明两个函数 —— `init_file_redirect_hooks()`（幂等、并发安全地装表）与 `preload_init()`（先从环境变量读配置再装表）。
- **边界**：本模块只做「路径映射 + 转发」，不关心 Hook 怎么装（[02-hook-backend.md](./02-hook-backend.md)）、不关心视图怎么隐藏（[04-hide.md](./04-hide.md)）、不关心 svc 怎么插桩（[05-syscall.md](./05-syscall.md)）。

## 入口与装表

| 位置 | 符号 | 职责 |
|---|---|---|
| `io/io_install.cpp:25` | `const HookSpec kPathHooks[]` | **100 条** `make_hook_spec(...)`，每条给出 symbol / replacement / `HookSlot` / `force_inline` |
| `io/io_install.cpp` | `install_all_hooks()` | `libc::Installer installer("libc.so")` → `installer.install(kPathHooks, std::size(kPathHooks))`（符号跳过开关 `BOX_IO_HOOKS_OFF` 已在精简 env 时移除，全量安装） |
| `io/io_install.cpp:221` | `init_file_redirect_hooks()` | `InstallOnce` 幂等保护；先 `prepare_exec_hook()` 备好 exec 所需常量，再 `install_all_hooks()`，最后 `finish()` |
| `io/io_install.cpp` | `preload_init()` | 读 `BOX_IO_INTERNAL_PREFIX` / `BOX_IO_EXTERNAL_PREFIX` / `BOX_IO_USER_ID` / `BOX_IO_HOST_PACKAGE` 写入配置（由宿主 JNI / exec 下发）；再调 `init_file_redirect_hooks()`。`BOX_IO_PATH_TRACE` 轨迹开关已移除，改由代码调用 `set_path_trace_enabled(true)` 开启 |

> 装表交给 `hook/libc/libc_hook.{h,cpp}` 的 `Installer`（`dlopen("libc.so")` + `dlsym`）。`preload_init()` 的注释点明了两平面差异：**访客进程**配置走环境变量下发，**宿主进程**没有这些变量，配置由 JNI `set*` 接口另行写入。

## 文件 / 子目录 → 职责

| 文件 | 职责 |
|---|---|
| `io/io_install.cpp` | 100 项 `kPathHooks[]` + `Installer` 调用 + 读 `BOX_IO_*` 配置 + `InstallOnce` 幂等入口 |
| `io/io_types.h`、`io/io_state.{h,cpp}`、`io/io_hooks.h` | 类型定义、配置状态（internal/external prefix、user_id、host_package）、**100 个 `HookSlot<T> g_xxx`** 与 `hooked_*` 声明 |
| `io/hook_call.h` | `pick_original(...)`（按多个别名槽取第一个已发布的 trampoline）/ `dispatch(original, fallback, ...)`（**有 trampoline 走它，否则退回裸 syscall**） |
| `io/redirect.h` + `io/redirect.cpp` | 配置与快照发布（`redirect_snapshot()` / `refresh_redirect_snapshot()`）、`thread_local PathArena{char slots[8][PATH_MAX]}`、`apply_redirect` 三兄弟 / `redirect_at_path` / `reverse_redirect_into` / `is_virtual_path` |
| `io/redirect_map.{h,cpp}` | **纯函数** `map_guest_path` / `path_is_virtual_under` / `reverse_map_path`；与 `Bcore/box-share/src/main/java/xin/micro/blackbox/PathRedirect.java` 一一对应 |
| `io/path_util.cpp` / `io/open_filter.{h,cpp}` | 路径拼接工具；`set_open_path_filter(OpenPathFilter)` 提供「同路径换内容」的挂点（crc 用） |
| `io/view_filter.{h,cpp}` | 4 个过滤器（`FdStatFilter` / `FdStatxFilter` / `PathViewFilter` / `DirentHideFilter`）+ `kDirentFilterRetries = 8`，crc 视图修正层用 |
| `io/path_trace.{h,cpp}` | 记录映射轨迹（`set_path_trace_enabled(true)` 开启），正常运行时零开销 |
| `io/syscall_util.{h,cpp}` | **~55 个 `sys_*` 裸 syscall 兜底**（`sys_fchownat` / `sys_utimensat` / `sys_statfs` …） |
| `io/exec_util.{h,cpp}` | exec 通用工具（shebang 解释器解析、DT_RUNPATH → LD_LIBRARY_PATH、SELinux 判定） |
| `io/exec_shim.{h,cpp}` | `resolve_guest_shim()` 产出 `ShimPaths{library, directory}`；解包清单查 `box::config` 的 shim 表（运行时由 link service 下发，编译期兜底见 `config/framework_config.h`） |
| `io/exec_env.{h,cpp}` | `build_exec_env(const ExecEnvRequest &)` 构造下发给新进程的 env |
| `io/hooks_exec.cpp` | `prepare_exec_hook()` + `hooked_execve()`（本模块最危险的函数，见下） |
| `io/hooks_open.cpp` | `open` / `open64` / `openat` / `__open_2` / `creat` 等 |
| `io/hooks_stat.cpp` | `stat` 家族 + `hooked_fstat`（crc 视图修正挂点） |
| `io/hooks_dir.cpp` | `getdents64` / `scandir` / `readdir`；自实现 `scandir_at()`；`hooked_getdents64` |
| `io/hooks_link.cpp` | `link` / `symlink` / `readlink` / `unlink` / `rename` |
| `io/hooks_meta.cpp` | `access` / `faccessat` / `statx` 等元信息 |
| `io/hooks_fs.cpp` | `statfs` / `statvfs` 等文件系统信息 |
| `io/hooks_perm.cpp` | `chmod` / `chown` / `utime` 等权限与时间戳 |
| `io/hooks_temp.cpp` | `mkstemp` / `mkdtemp` / `mktemp` 家族（进入 libc 前换真实路径，返回后 `commit()` 等长拷回） |
| `io/hooks_mnt.cpp` | `mount` / `umount` / `quotactl`（source 与 special 只在绝对路径才映射） |
| `io/hooks_cwd.cpp` | `getcwd` / `chdir` |
| `io/hooks_xattr.cpp` | `getxattr` / `setxattr` / `listxattr` 家族 |
| `io/io_util.h` | 内部共享小工具 |

## 调用链（每个 hook 本体）

```
libc 调用方 (访客 so 经 GOT/PLT 进入)
        │  hooked_xxx(path, ...)
        ▼
  ┌───────────────────────────────────────────────────────────┐
  │ 1. 重定向路径：apply_redirect_*(path) / redirect_at_path() │
  │    查 redirect_snapshot() 快照 + redirect_map 纯函数         │
  │    命中 → 真实路径；未命中 → 原路径                          │
  │ 2. 可选 open_filter / view_filter 修正（crc / 同路径换内容）│
  └───────────────────────────────────────────────────────────┘
        │
        ▼
  dispatch(pick_original(g_xxx, g_xxx_alias...),  sys_xxx, args...)
        │                    │                       │
        │         已发布 trampoline              裸 syscall
        ▼                    │                       │
   真实 libc 实现  ◄─────────┴───────────────────────┘
   (安装窗口 / hook 失败 / force_inline=false 覆盖不到时走兜底)
```

**每个 hook 本体只做两件事：映射路径 + `dispatch`。** 别在 `hooked_*` 里塞业务逻辑（如「同一路径返回不同内容」）—— 那是 `open_filter` 的 `set_open_path_filter` 挂点。

### 三入口按分配语义分工

`redirect.h` 有三个名字相近的入口，**按「路径缓冲归谁分配」区分，不能混用**：

| 入口 | 缓冲归属 | 适用 / 禁用场景 |
|---|---|---|
| `apply_redirect_into(path, char *out, size_t)` | **调用方缓冲** | 通用；`apply_redirect()` 内部就是 `apply_redirect_into(path, acquire_path_slot(), PATH_MAX)` |
| `apply_redirect_buf(...)` | **线程局部槽**（`PathArena` 8 槽 × `PATH_MAX`） | **vfork 安全**：不碰堆、不构造 `std::string`；`acquire_path_slot()` 循环取空闲槽，用完 `release_path_slot()` |
| `apply_redirect(path, std::string &)` | **`std::string`（堆）** | **禁止在 vfork 子进程 / 安装窗口内使用**：会分配内存、可能进 libc |

> `AtPath::original` 字段不能删：`thread_local` 的 `storage` 为空时 `path()` 要回退返回它。
> `apply_redirect` 被大量入口共用，**绝不能**在里面塞「同路径换内容」逻辑 —— 会让所有入口行为悄悄改变；这类需求走 `open_filter::set_open_path_filter`。

## arm64 符号可用性（加新 hook 前必读）

`libc.map.txt` 标 **`# arm x86`** 的符号在 arm64 **不导出**，别往 `kPathHooks[]` 里加：

- `__openat`、`__open`、`__getcwd`、`__fstatfs64` —— 不导出；
- `open`/`openat` 系列在 arm64 只能 hook **`__open_2` / `__openat_2`**（FORTIFY 变体）。

arm64 **根本不存在**这些符号，不要写进安装表：

`execveat`、`name_to_handle_at`、`open_by_handle_at`、`fchmodat2`、`faccessat2`、`openat2`、`shm_open`、`statmount`、`euidaccess`。

**不需要单独 hook**（libc 内部实现最终落到已覆盖的入口，或走了 syscall）：

`posix_spawn*`、`system`、`popen`、`fexecve`、`tempnam`、`glob`、`fts_*`、`dlopen`。

## 两份真源（DEVELOPER.md 硬规则）

> **映射规则只有两份真源**：`Bcore/box-native/src/main/jni/io/redirect_map.cpp` 与
> `Bcore/box-share/src/main/java/xin/micro/blackbox/PathRedirect.java`。
> DEVELOPER.md 明确 `PathRedirect.java` 是 `redirect.cpp` 的 Java 实现 —— **改一边必须同步改另一边**。
> 配置/快照状态放 `redirect.cpp`，纯映射函数放 `redirect_map.cpp`，Java 侧只有 `PathRedirect.java` 一份逻辑。

`redirect_map.h:11` 的注释也写了「与 `Bcore/box-share/.../PathRedirect.java` 一一对应，两边必须同步修改」。

## 兜底一律走裸 syscall

`hook_call.h` 的 `dispatch(original, fallback, ...)` 在「trampoline 未发布」时调 `fallback`，即 `io/syscall_util.{h,cpp}` 的 `sys_*`。这是安装窗口（hook 还没装完）与 hook 失败时的安全网，务必保证每个 `hooked_*` 都有对应裸 syscall：

- `chown` → `sys_fchownat`；`utime` → `sys_utimensat`；
- `statvfs` 由 `sys_statfs` 逐字段转换，且**清掉 `f_flags` 私有位 `ST_VALID = 0x0020`**；
- `scandir` 走自实现 `scandir_at()`，目录项按 `(d_reclen + 3) & ~3` 复制；
- 没有裸 syscall 可降级的 `pathconf` **明确返回 `ENOSYS`**，不要伪造成功。

> ⚠️ `io/io_install.cpp` 现在一条 `force_inline` 都没有：`getdents64`（`:70`）与 `execve`（`:166-167`）被 `6f692e0` 改成 `false`。后果：`readdir → getdents64`、`system/popen → execve` 的 **libc 内部直接调用不再被自动覆盖**（PLT 腿盖不到），只有访客 so 走 GOT 的调用会被拦。

## `execve` —— 本模块最危险的函数

`io/hooks_exec.cpp` 的 `hooked_execve()`（`:213`）要重写 argv/env、处理解释器与动态链接器、且常跑在 **vfork 子进程**（复用父线程栈、不能分配堆、不能调大部分 libc）：

```
hooked_execve(path, argv, envp)
   │  g_argv_busy.exchange(true) 抢 ArgvScratch  ← 抢不到就原样 sys_execve 退回
   ▼
   ├─ 解析 shebang 解释器 / DT_RUNPATH → LD_LIBRARY_PATH
   ├─ SELinux 受限时 linker64 "PROGRAM ARGS" 代跑
   │    kSystemLinkerPath = "/system/bin/linker64"  (:34)
   ├─ build_exec_env(ExecEnvRequest) → 10 项下发 env
   └─ finish(): 先 g_argv_busy.store(false) 再 exec_final()   (:233-238)
                ▲ 顺序不能反：execve 成功不返回，vfork 父进程必须看到标志已清
```

| 约束 | 说明 |
|---|---|
| `ArgvScratch` / `EnvScratch` | 约 **60KB** 定长结构，**全部放 `.bss`**（不是栈、不是堆） |
| `g_argv_busy` | `std::atomic<bool>` 单飞；`exchange(true)` 抢不到说明别的线程正在 exec，原样 `sys_execve` 退回，绝不并发复用同一块 scratch |
| `finish()` 顺序 | **先 `store(false)` 再 `exec_final`**；若反过来，成功 execve 后父进程看到的仍是 busy，下一次 exec 全部退化 |
| `inject_guest` | `request.inject_guest = program_is_guest \|\| interpreter_is_guest \|\| virtual_process`（`hooks_exec.cpp:312`）—— **必须把「本进程是虚拟进程」算进去**，否则原生 ELF 直接执行的孙进程丢注入 |
| 失败轨迹 | `<internal_prefix>/exec_trace.log`，限 **200 行** `kTraceLineLimit`（`hooks_exec.cpp:40`），轨迹写入只用 `write(2)` 不用 libc IO |

> 这些约束与 [01-overview.md](./01-overview.md) 的栈预算是同一条：栈上残留已清零，大缓冲全走 `.bss` / `thread_local`。

### env 下发链（10 项）

`io/exec_env.cpp` 的 `build_exec_env(const ExecEnvRequest &)`（`:317`）构造新进程环境：

| 项 | 值 |
|---|---|
| `BOX_VM_PRELOAD` | `1`（`exec_env.cpp` `push_env("BOX_VM_PRELOAD=1")`，新进程 constructor 由此被门控） |
| `BOX_VPID` | `<n>`（唯一引导变量，子进程凭它向 link service 取回 clientconfig） |
| 至多 6 个 `BOX_*` | 内部/外部前缀、user id、host package、link identity 等 |
| `LD_LIBRARY_PATH` / `LD_PRELOAD` | `:519` / `:529`，指向解包出来的 shim 目录 |

`kInjectedEnvEntries = 10`（`exec_env.cpp:28`）。**旧的 `BOX_IO_*` / `BOX_VM_*` / `BOX_HIDE_*` 全部丢弃**（`envp` 过滤掉这些前缀，`:448` 注释「旧值会盖住新值」），由本函数统一重建 —— 这样 exec 链上策略不会被访客自带的旧值污染。`EnvScratch::box_hide_entry[64]` 存放掩码字符串；容量检查 `env_count + kInjectedEnvEntries > kEnvCapacity` 时 `build_exec_env` 返回 `nullptr`，调用方沿用原 `envp` 并记一条 env-overflow 轨迹。

> `docs/new-native.md` 的规划是「`exec_env.cpp` 构造 `LD_PRELOAD` 不再传一堆环境变量、只传一个 `vpid`，由 service 发放 clientconfig」。当前源码仍是 10 项 env，规划见 [07-link-channel.md](./07-link-channel.md)。

## 硬约束 / 陷阱（速查）

- 新增 `.cpp` 必须同步改 `Bcore/box-native/src/main/jni/CMakeLists.txt` 的 `BOX_IO_SOURCES`（24 个显式列举）；新增 hook 符号必须加进 `io_install.cpp:25` 的 `kPathHooks[]`，否则不生效。
- **`redirect_map.cpp` 与 `PathRedirect.java` 必须同步**（DEVELOPER.md 硬规则）。
- 三入口按分配语义用；`apply_redirect(std::string&)` 禁止出现在 vfork 路径。
- arm64 别加 `# arm x86` 不导出符号；不存在 `openat2` / `faccessat2` / `execveat` 等。
- 每个 `hooked_*` 必须有裸 syscall 兜底；`pathconf` 明确返回 `ENOSYS`。
- `hooks_temp.cpp` 的 mktemp 家族：进入 libc 前换真实路径，调用后 `commit()` **等长拷回** —— 调用方缓冲长度未知，绝不能整串覆盖。
- `hooks_mnt.cpp` 的 `mount` source 与 `quotactl` special **只在绝对路径才映射**。
- 栈上残留已清零，大缓冲全 `thread_local` / `.bss`；`ArgvScratch`/`EnvScratch` 单飞。
- `apply_redirect` 里不塞「同路径换内容」，走 `set_open_path_filter`。

## 延伸阅读

- [../20-java/07-share-layer.md](../20-java/07-share-layer.md) — Java 侧 `PathRedirect.java` 所在的 share 层
- [../50-guides/02-hard-rules.md](../50-guides/02-hard-rules.md) — 两份真源、DEVELOPER.md 硬规则汇总
- [../50-guides/03-config-and-env.md](../50-guides/03-config-and-env.md) — `BOX_IO_*` 环境变量总表
- [./07-link-channel.md](./07-link-channel.md) — link 通道的 env 下发规划与「无 java space」根因
- [../../AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md) — §4.3 io 全量清单、§5.4 栈预算、§8 变更
