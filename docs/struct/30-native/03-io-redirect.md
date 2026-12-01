# 03 · 路径重定向（`io/`）

> 本文讲 `Bcore/box-native/src/main/jni/io/`：Native 层最核心、体量最大的业务模块 —— hook 掉 libc 里所有接收路径参数的 IO 函数，在参数下发内核之前把访客逻辑路径映射成宿主真实路径（或反过来）。它是「让访客以为自己有一套文件系统」的落地实现。

## 职责 / 定位

- **规模**：**1 个公共头 `io/io.h` + 18 个 `.cpp`**，一张表覆盖 **100 个 libc 符号**。
- **入口**：`io/io.h` 的 `class box::Io` 声明两个函数 —— `Io::init_file_redirect_hooks()`（幂等、并发安全地装表）与 `Io::preload_init()`（preload 模块入口，只调前者）。
- **边界**：本模块只做「路径映射 + 转发」，不关心 Hook 怎么装（[02-hook-backend.md](./02-hook-backend.md)）、不关心视图怎么隐藏（[04-hide.md](./04-hide.md)）、不关心 svc 怎么插桩（[05-syscall.md](./05-syscall.md)）、不关心 `execve` 的 env/argv 重写（已拆到 `exec/`，见 [本节末尾](#execve--本模块最危险的函数)）。

## 入口与装表

| 位置 | 符号 | 职责 |
|---|---|---|
| `io/io_install.cpp:11` | `const Hook::Spec kPathHooks[]` | **100 条** `Hook::make_spec(symbol, replacement, Io::g_xxx)`，每条给出 symbol / replacement / `Hook::Slot`（`force_inline` 走默认 `false`） |
| `io/io_install.cpp:227` | `install_all_hooks()` | `Hook::Installer installer("libc.so")` → `installer.install(kPathHooks, std::size(kPathHooks))`（全量安装，无符号跳过开关） |
| `io/io_install.cpp:237` | `Io::init_file_redirect_hooks()` | `Hook::Once g_install_once.begin()` 幂等保护；先 `prepare_exec_hook()` 备好 exec 所需常量，再 `install_all_hooks()`，最后 `finish()` |
| `io/io_install.cpp:247` | `Io::preload_init()` | 只调 `init_file_redirect_hooks()`。重定向配置不读任何环境变量：link 模块（priority=0，排在 io 之前）已按 vpid 从宿主 service 取回 clientconfig 并发布到快照里；宿主进程的配置由 JNI 入口写入 |

> 装表交给 `Hook::Installer`（实现在 `hook/libc_hook.cpp`：`dlopen("libc.so")` + `dlsym`）。**访客进程**的配置来自 link service 按 vpid 下发的 clientconfig，**宿主进程**的配置由 JNI `set*` 接口写入 —— 两条路都落到同一个重定向快照里。

## 文件 → 职责

`io/` 现在只有一个公共头，全部实现平铺：

| 文件 | 职责 |
|---|---|
| `io/io.h` | **唯一的公共头**，`class box::Io`：~60 个函数指针 typedef（`OpenFunc` … `InotifyAddWatchFunc`）、**101 个 `static Hook::Slot g_xxx`**、全部 `hooked_*` 声明、`redirect_snapshot` / `apply_redirect*` / 过滤挂点、`init_file_redirect_hooks()` / `preload_init()`；`init_file_redirect_hooks()` 前还声明了 `hooked_execve()` 与 `prepare_exec_hook()`（**实现放在 `exec/hooks_exec.cpp`**） |
| `io/io_install.cpp` | 100 项 `kPathHooks[]` + `Hook::Installer` 调用 + `Hook::Once` 幂等入口 |
| `io/io_state.cpp` | **101 个 `Hook::Slot Io::g_xxx` 的定义**（`g_open` … `g_inotify_add_watch`），只放槽，不放逻辑 |
| `io/redirect.cpp` | 配置与快照发布（`Io::redirect_snapshot()` / `refresh_redirect_snapshot()`）、`thread_local PathArena`、`apply_redirect` 三兄弟 / `redirect_at_path_buf` / `reverse_redirect_into` / `is_virtual_path` |
| `io/redirect_map.cpp` | **纯函数** `Io::map_guest_path` / `path_is_virtual_under` / `reverse_map_path`；与 `Bcore/box-share/src/main/java/xin/micro/blackbox/PathRedirect.java` 一一对应 |
| `io/path_util.cpp` | 路径拼接工具：`Io::resolve_at_path_into()` / `Io::fallback_realpath()` |
| `io/open_filter.cpp` | `Io::set_open_path_filter(OpenPathFilter)` 提供「同路径换内容」的挂点（crc 用） |
| `io/view_filter.cpp` | 4 个过滤器（`FdStatFilter` / `FdStatxFilter` / `PathViewFilter` / `DirentHideFilter`）+ `Io::kDirentFilterRetries = 8`，crc 视图修正层用 |
| `io/hooks_open.cpp` | `open` / `open64` / `openat` / `__open_2` / `creat` 等 |
| `io/hooks_stat.cpp` | `stat` 家族 + `hooked_fstat`（crc 视图修正挂点）+ 匿名命名空间的 `view_path()`（先过 `Io::filter_path_view` 再转发） |
| `io/hooks_dir.cpp` | `getdents64` / `scandir` / `readdir`；自实现 `scandir_at()`；`hooked_getdents64` |
| `io/hooks_link.cpp` | `link` / `symlink` / `readlink` / `unlink` / `rename` |
| `io/hooks_meta.cpp` | `access` / `faccessat` / `statx` 等元信息 |
| `io/hooks_fs.cpp` | `statfs` / `statvfs` 等文件系统信息 |
| `io/hooks_perm.cpp` | `chmod` / `chown` / `utime` 等权限与时间戳 |
| `io/hooks_temp.cpp` | `mkstemp` / `mkdtemp` / `mktemp` 家族（进入 libc 前换真实路径，返回后 `commit()` 等长拷回） |
| `io/hooks_mnt.cpp` | `mount` / `umount` / `quotactl`（source 与 special 只在绝对路径才映射） |
| `io/hooks_cwd.cpp` | `getcwd` / `chdir` |
| `io/hooks_xattr.cpp` | `getxattr` / `setxattr` / `listxattr` 家族 |

**已从 `io/` 拆出 / 删除的东西**（别在这里找）：

- `io/exec_env.{h,cpp}`、`io/exec_shim.{h,cpp}`、`io/exec_util.{h,cpp}`、`io/hooks_exec.cpp` → **`exec/` 目录**（`exec/exec.h` 的 `class box::Exec` + 4 个 `.cpp`）；
- `io/syscall_util.{h,cpp}` → `common/syscall_util.{h,cpp}`（`namespace box` 内的 ~57 个 `sys_*` 裸 syscall）；
- `io/io_util.h` → `common/util.h`（`class box::Util`：`format_decimal` / `base_name` / `normalize_path_in_place` / `pread_exact` + `struct FixedBuffer`）；
- **`io/path_trace.{h,cpp}` 整个删除**：路径追踪特性连同 `Io::set_path_trace_enabled(bool)` 与 `trace_path_map` 一起移除，`io/` 不再有任何运行期调试开关；
- `io/io_types.h` / `io/io_state.h` / `io/redirect.h` / `io/redirect_map.h` / `io/path_util.h` / `io/open_filter.h` / `io/view_filter.h` / `io/io_hooks.h` / `io/io_hook.h` / `io/hook_call.h`：头文件全部并入 `io/io.h`。

## 调用链（每个 hook 本体）

```
libc 调用方 (访客 so 经 GOT/PLT 进入)
        │  hooked_xxx(path, ...)
        ▼
  ┌───────────────────────────────────────────────────────────┐
  │ 1. 重定向路径：apply_redirect_buf() / redirect_at_path_buf() │
  │    查 redirect_snapshot() 快照 + redirect_map 纯函数         │
  │    命中 → 真实路径；未命中 → 原路径                          │
  │ 2. 可选 filter_path_view / filter_open_path / fd_* filter    │
  └───────────────────────────────────────────────────────────┘
        │
        ▼
  XxxFunc original = reinterpret_cast<XxxFunc>(Hook::slot_get(g_xxx));
  if (original != nullptr) return original(path, ...);
  return sys_xxx(path, ...);
        │                    │                       │
        │         已发布 trampoline              裸 syscall
        ▼                    │                       │
   真实 libc 实现  ◄─────────┴───────────────────────┘
   (安装窗口 / hook 失败 / PLT 腿覆盖不到时走兜底)
```

**每个 hook 本体只做三件事：映射路径 + 取槽 + 转发。** 别在 `hooked_*` 里塞业务逻辑（如「同一路径返回不同内容」）—— 那是 `Io::set_open_path_filter` 挂点。

> **没有 `hook_call.h` 了**：`pick_original(...)` 与变参 `dispatch(original, fallback, ...)` 已删除（它们依赖变参模板与 `std::function`）。现在这 ~84 处调用点各写各的显式三行 —— `Hook::slot_get(g_xxx)`（别名取 `Hook::slot_get2(g_xxx, g_xxx64)`）→ null 检查 → 裸 syscall 兜底。看起来重复，但换来了「零模板、零变参、零 `std::function`」，也让每个 hook 的兜底路径在源码里直接可读。

### 三入口按分配语义分工

`io/io.h` 有三个名字相近的入口，**按「路径缓冲归谁分配」区分，不能混用**：

| 入口 | 缓冲归属 | 适用 / 禁用场景 |
|---|---|---|
| `Io::apply_redirect_into(path, char *out, size_t)` | **调用方缓冲** | 通用；`apply_redirect()` 内部就是 `apply_redirect_into(path, acquire_path_slot(), PATH_MAX)` |
| `Io::apply_redirect_buf(path)` | **线程局部槽**（`thread_local PathArena`，环形取槽） | **vfork 安全**：不碰堆、不构造 `std::string`；`acquire_path_slot()` 循环取空闲槽 |
| `Io::apply_redirect(path, std::string &)` | **`std::string`（堆）** | **禁止在 vfork 子进程 / 安装窗口内使用**：会分配内存、可能进 libc |

> `AtPathView` 的 `path()` 在 `mapped == nullptr` 时回退返回 `original`，这个回退不能删。
> `apply_redirect` 被大量入口共用，**绝不能**在里面塞「同路径换内容」逻辑 —— 会让所有入口行为悄悄改变；这类需求走 `Io::set_open_path_filter`。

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

`io/redirect_map.cpp` 顶部的注释也写了「与 `Bcore/box-share/.../PathRedirect.java` 一一对应，两边必须同步修改」。

## 兜底一律走裸 syscall

每个 `hooked_*` 在 `Hook::slot_get` 返回 `nullptr` 时都要落到 `common/syscall_util.{h,cpp}` 的 `sys_*`（`namespace box` 内的自由函数，~57 个）。这是安装窗口（hook 还没装完）与 hook 失败时的安全网，务必保证每个 `hooked_*` 都有对应裸 syscall：

- `chown` → `sys_fchownat`；`utime` → `sys_utimensat`；
- `statfs` / `statvfs` 各有 `sys_statfs` / `sys_statvfs` 直接对应；
- `scandir` 走自实现 `scandir_at()`，目录项按 `(d_reclen + 3) & ~3` 复制；
- 没有裸 syscall 可降级的 `pathconf` **明确设 `errno = ENOSYS` 并返回 `-1`**，不要伪造成功（`io/hooks_stat.cpp:141`）。

> ⚠️ `io/io_install.cpp` 现在一条 `force_inline` 都没有：`kPathHooks[]` 的 100 条 `Hook::make_spec(...)` 全部走默认参数，`getdents64` 与 `execve` 也不例外。后果：`readdir → getdents64`、`system/popen → execve` 的 **libc 内部直接调用不再被自动覆盖**（PLT 腿盖不到），只有访客 so 走 GOT 的调用会被拦。

## `execve` —— 本模块最危险的函数

`execve` 的 hook 本体**已搬出 `io/`**，落在 `exec/hooks_exec.cpp`（声明仍留在 `io/io.h` 的 `class Io` 里，因为槽 `Io::g_execve` 与安装表 `kPathHooks[]` 都在 io 侧）。它要重写 argv/env、处理解释器与动态链接器、且常跑在 **vfork 子进程**（复用父线程栈、不能分配堆、不能调大部分 libc）：

```
Io::hooked_execve(path, argv, envp)                    // exec/hooks_exec.cpp:181
   │  g_argv_busy.exchange(true) 抢 ArgvScratch  ← 抢不到就原样 sys_execve 退回 (:193)
   ▼
   ├─ 解析 shebang 解释器 / DT_RUNPATH → LD_LIBRARY_PATH
   ├─ SELinux 受限时 linker64 "PROGRAM ARGS" 代跑
   │    kSystemLinkerPath = "/system/bin/linker64"  (exec/hooks_exec.cpp:21)
   ├─ Exec::build_exec_env(ExecEnvRequest) → 4 项注入 env
   └─ finish(): 先 g_argv_busy.store(false) 再 exec_final()   (:116 → :118)
                ▲ 顺序不能反：execve 成功不返回，vfork 父进程必须看到标志已清
```

| 约束 | 说明 |
|---|---|
| `ArgvScratch` / `EnvScratch` | 约 **60KB** 定长结构（`exec/hooks_exec.cpp:32`、`exec/exec_env.cpp:21`），**全部放 `.bss`**（不是栈、不是堆） |
| `g_argv_busy` | `std::atomic<bool>` 单飞（`exec/hooks_exec.cpp:40`）；`exchange(true)` 抢不到说明别的线程正在 exec，原样 `sys_execve` 退回，绝不并发复用同一块 scratch |
| `finish()` 顺序 | **先 `store(false)` 再 `exec_final`**；若反过来，成功 execve 后父进程看到的仍是 busy，下一次 exec 全部退化 |
| `inject_guest` | `request.inject_guest = program_is_guest \|\| interpreter_is_guest \|\| virtual_process`（`exec/hooks_exec.cpp:247`）—— **必须把「本进程是虚拟进程」算进去**，否则原生 ELF 直接执行的孙进程丢注入 |
| 失败轨迹 | `<internal_prefix>/exec_trace.log`，限 **200 行** `kTraceLineLimit`（`exec/hooks_exec.cpp:23`），轨迹写入只用 `write(2)` 不用 libc IO |
| 装表前准备 | `Io::prepare_exec_hook()`（`exec/hooks_exec.cpp:165`）在装表之前调一次：`dladdr(&Io::hooked_execve)` 定位本库、发布 shim 路径与快照 —— 因为 `hooked_execve` 内部不能再分配 |

> 这些约束与 [01-overview.md](./01-overview.md) 的栈预算是同一条：栈上残留已清零，大缓冲全走 `.bss` / `thread_local`。

### env 下发链

`exec/exec_env.cpp` 的 `Exec::build_exec_env(const ExecEnvRequest &)` 构造新进程环境：

| 项 | 值 |
|---|---|
| `BOX_VPID` | `<父进程的 vpid>`（唯一引导变量；子进程凭它上报父 vpid，由 service 分配自己的 vpid 并回下 clientconfig） |
| `LD_LIBRARY_PATH` / `LD_PRELOAD` | 指向解包出来的 shim 目录 |

`kInjectedEnvEntries = 4`（`exec/exec_env.cpp:18`，留余量）。**调用方 envp 里旧的 `BOX_VPID` 会被丢弃**（`entry_name_is` 过滤，注释「旧值会盖住新值」）。容量检查 `env_count + kInjectedEnvEntries > kEnvCapacity` 时 `build_exec_env` 返回 `nullptr`，调用方沿用原 `envp` 并记一条 env-overflow 轨迹。

## 硬约束 / 陷阱（速查）

- 新增 `.cpp` 必须同步改 `Bcore/box-native/src/main/jni/CMakeLists.txt` 的 `BOX_IO_SOURCES`（18 个显式列举）；`exec/` 下的文件属于 `BOX_EXEC_SOURCES`，别混。新增 hook 符号必须加进 `io/io_install.cpp:11` 的 `kPathHooks[]`，否则不生效。
- 槽必须定义在 `io/io_state.cpp`（`Hook::Slot Io::g_xxx;`），声明与 typedef 在 `io/io.h`。
- **`redirect_map.cpp` 与 `PathRedirect.java` 必须同步**（DEVELOPER.md 硬规则）。
- 三入口按分配语义用；`apply_redirect(std::string&)` 禁止出现在 vfork 路径。
- arm64 别加 `# arm x86` 不导出符号；不存在 `openat2` / `faccessat2` / `execveat` 等。
- 每个 `hooked_*` 必须有裸 syscall 兜底；`pathconf` 明确 `ENOSYS`。
- `hooks_temp.cpp` 的 mktemp 家族：进入 libc 前换真实路径，调用后 `commit()` **等长拷回** —— 调用方缓冲长度未知，绝不能整串覆盖。
- `hooks_mnt.cpp` 的 `mount` source 与 `quotactl` special **只在绝对路径才映射**。
- 栈上残留已清零，大缓冲全 `thread_local` / `.bss`；`ArgvScratch`/`EnvScratch` 单飞。
- `apply_redirect` 里不塞「同路径换内容」，走 `Io::set_open_path_filter`。
- `io/` 里**不要**再引入 lambda / `std::function` / 变参模板（本次重构已把这些清零）；需要多态就写函数指针 + `void *context`。

## 延伸阅读

- [../20-java/07-share-layer.md](../20-java/07-share-layer.md) — Java 侧 `PathRedirect.java` 所在的 share 层
- [../50-guides/02-hard-rules.md](../50-guides/02-hard-rules.md) — 两份真源、DEVELOPER.md 硬规则汇总
- [../50-guides/03-config-and-env.md](../50-guides/03-config-and-env.md) — `BOX_VPID` 与 exec 链继承
- [./07-link-channel.md](./07-link-channel.md) — link 通道的 env 下发规划与「无 java space」根因
- [../../AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md) — §4.3 io 全量清单、§5.4 栈预算、§8 变更
