# 05 · syscall 观察点（`syscall/`）

> 本文讲 `Bcore/box-native/src/main/jni/syscall/`。一句话概括职责：**只做一件事 —— 把应用 SO 里的 `svc #0` 站点找出来，装上 Dobby instrumentation**。它不是「拦截 libc 的 syscall 包装函数」（那是 `io/` 用 PLT hook 做的），而是直接在应用自带 SO 的机器码里找 `svc` 指令、在指令执行前拿到寄存器上下文。

## 职责 / 定位

- **不碰 libc、不碰系统库**：`is_system_library_path()` 排除 `libc.so` 等，应用调 `openat/read` 走的是 libc 内部的 `svc`，本模块**永不命中**；
- **只插桩应用 SO**（含 `libil2cpp.so`、游戏 Mod 的 so、检测方自带的探针 so）；
- 消费者通过 `register_svc_observer(nr, observer)` 登记关心的 syscall 号，本模块据此决定哪些站点值得改写；
- 与 [02-hook-backend.md](./02-hook-backend.md) 的关系：本模块自己用 Dobby `DobbyInstrument` 而非 `hook_backend` 的 `HookInstall`（instrumentation 与函数替换是两套 API），但 `hooks/mprotect.cpp` 的 libc inline hook 是 `force_inline` 使用点。

## 文件 / 子目录 → 职责

| 文件 | 职责 |
|---|---|
| `syscall/BinarySyscallFinder.{h,cpp}` | **AArch64 指令识别**：扫描 `svc #0`，回溯 `x8` 的 `movz`/`movk`/`movn` 序列静态解出 syscall 号；解不出记 `-1` |
| `syscall/syscall_scan.{h,cpp}` | **机制层**：maps 解析、可执行区间枚举、`scan_memory_range()` 分块扫描与 `kScanLookBehind` 回溯、`PatchGuard` 串行化、`read_self_memory()`、`prepare_code_page_for_patch()`、`is_library_linked()`、`is_framework_owned_directory()` |
| `syscall/hooks/` | **语义层**：`hooks/open.cpp` 登记 `__NR_openat` / `__NR_openat2` 观察者并打印；`hooks/mprotect.cpp` 的 `on_mprotect_syscall` 与 libc inline hook 安装点；`hooks/hooks.cpp` 消费者登记入口；`hooks/hooks.h` 声明 |
| `syscall/syscall_hook.{h,cpp}` | **策略层**：`g_intercepted_syscalls[]` 位图分派、`register_svc_observer()`、`hook_syscall_site()` 按消费者插桩、`on_syscall_instruction()` 唯一决策点、库加载监听（`on_load_return` / `scan_after_load`）、`register_library_load_observer()` |

### 分层单向（依赖方向不可倒）

```
   syscall/hooks/          语义：open 打印 / mprotect 扫描 / 观察者实现
          ▲ 登记 (register_svc_observer)
          │
   syscall/syscall_hook    策略：位图分派、按消费者插桩、加载监听
          ▲ 调用扫描 / 安装
          │
   syscall/syscall_scan    机制：maps、可执行区间、PatchGuard、read_self_memory
          ▲ 找站点
          │
   syscall/BinarySyscallFinder   AArch64：svc #0 + 回溯 x8 (movz/movk/movn)
          │
   应用 SO 的 r-x 段（libc.so 等系统库被排除）
```

`syscall_scan` 不认识任何具体 syscall 号，`BinarySyscallFinder` 不认识任何策略；反过来 `hooks/` 不碰机器码。

## 安装策略：**只插桩「现在就有消费者」的号**

`syscall_hook.cpp:344` 的 `hook_syscall_site()` 是站点安装的唯一入口（0.8.4-W 起）：

```cpp
if (!instrument_all_sites_enabled()) {
    if (syscall_number < 0) return true;              // 静态解不出号，连「有没有消费者」都无法判断
    if (!is_syscall_intercepted(syscall_number)) return true;   // 位图里没登记 → 跳过
}
...
instrument_with_checks(site, on_syscall_instruction, "svc site", false);
```

- **`on_syscall_instruction()`（`syscall_hook.cpp:377`）是运行期唯一决策点**：读 `x8` → `is_syscall_intercepted(nr)` 快路径 → 分派给观察者；
- `g_intercepted_syscalls[kSyscallMaskBits/64]`（`syscall_hook.cpp:40`）是「哪些号有模块关心」的位图；`any_intercepted_syscall()` 为 false 时整条扫描/插桩链路直接跳过；
- **为什么不能全量插桩**：`DobbyInstrument` 会在站点处改写指令字节，而很多应用 SO 自带完整性校验或按字节特征（AOB / signature scan）定位函数。把 `libil2cpp.so` 里所有 `svc #0` 都改成跳板后，扫描直接找不到特征 —— 实测 Mod 报 **`"expected 1 match, found 0"`**，后续 patch 打在错位置，几秒后 **SIGSEGV**（AGENTS_MEMORY §5.5-4.3，0.8.4-W 实测）。被改写的号若没有消费者，运行期也是立刻返回 —— 纯收益为负。
- **A/B 开关**：`BOX_VM_SYSCALL_INSTRUMENT_ALL=1` → `instrument_all_sites_enabled()` 恢复全量；全量模式下仍可用 `skip_unknown_sites_enabled()`（`BOX_VM_SYSCALL_SKIP_UNKNOWN_SITES`）排除 `-1` 站点。

**就绪判据 `is_library_linked()`（`syscall_scan.cpp:673`）**：一次 `dl_iterate_phdr` 返回即视为加载结束。**不能按 maps 可执行段去 patch** —— 那时库可能还在自解密/自校验，改字节会把它改坏。

## 安装前四道校验：`instrument_with_checks`（`syscall_hook.cpp:240`）

```
 DobbyInstrument 之前 / 之后，全部串行在 PatchGuard（g_install_mutex）里
 ┌──────────────────────────────────────────────────────────────┐
 │ 1. 4 字节对齐：site 地址必须 4-byte aligned                  │
 │ 2. 16 字节窗口：kInstrumentPatchSize = 16 必须落在同一 r-x  │
 │    映射（query_memory_range），不能跨 VMA                    │
 │ 3. prepare_code_page_for_patch(site)  (:862)                 │
 │    预演 mprotect 加写权限并恢复；MAP_SHARED 只读页会 EACCES  │
 │    → 该页上所有站点直接放弃，不写坏                         │
 │ 4. PatchGuard 串行：DobbyInstrument 前后各 read_self_memory  │
 │    对比 4 字节；不一致 / 安装失败 → 静默撤销登记（g_instrumented）│
 └──────────────────────────────────────────────────────────────┘
```

- **读内存一律 `read_self_memory()`**（`syscall_scan.cpp:824`，raw `process_vm_readv`），**不用 libc 版** —— crc 模块 hook 了 libc 的 `read`/`pread`，走 libc 会读到被伪装过的内容；
- `scan_memory_range()`（`:1016` 起）**fail-closed**：区间必须无空洞、可读、（默认）可执行，否则一个站点都不扫；内部按 64KB 分块，带 `kScanLookBehind = 64` 字节重叠窗口供跨块的 `x8` 回溯；
- **排除目录 `is_framework_owned_directory()`（`syscall_scan.cpp:119`）**：`/virtual/cache/`、`/virtual/system/`、`/files/.shim/`（按**目录**判定，不按文件名）。

## 观察者表与容量

| 常量 | 值 | 位置 | 说明 |
|---|---|---|---|
| `kMaxSvcObservers` | `16` | `syscall_hook.h:39` | 注释「open 日志 3 + crc 7 + 余量」；表满 `register_svc_observer` 返回 `false` + `LOGW` |
| `kSyscallMaskBits` | `512` | `syscall_hook.h:40` | 位图覆盖的 syscall 号上限 |
| `kMaxLibraryLoadObservers` | `4` | `syscall_hook.h:69` | 库加载回调表（crc 的 `on_library_loaded` 占一格，见 [06-crc.md](./06-crc.md)） |

模块正常时**完全静默**（只留 `LOGE` 与真正异常的 `LOGW`），不要为了「看得见」在热路径加日志。

## 两个 hooks 的具体行为

**`hooks/mprotect.cpp` —— libc inline hook 默认不装**

- `:158` 是 `force_inline=true` 的安装点（`on_mprotect_syscall` 的入口补丁），但 `:153` 注释明确：**默认不装**；
- 要装需 `BOX_VM_ALL_EXEC_MEM_SYSCALL_HOOK=1`，或运行期 `box_vm_set_all_executive_mem_syscall_hook(true)` 由 `set_exec_mem_hook_installer` 补装；
- **不要改回无条件安装**：`DobbyHook(mprotect)` 一次成功后，下一次以地址 0 调用会崩在 `DobbyCodePatch+208`；默认配置下没有消费者，收益为 0。

**`hooks/open.cpp` —— svc 观察者示例**

- 登记 `__NR_openat` / `__NR_openat2`（有 `__NR_open` 的平台再加），打印 `open: openat at 0x...: dirfd=... flags=0x... "path"`；
- 上限 `BOX_VM_LOG_OPEN`，`kDefaultLogLimit = 0`（`open.cpp:49`）→ **默认关**；`0` 关 / `all` 不限 / 其它整数 = 前 N 次；
- 路径用 `process_vm_readv` 自读，非法指针只 `EFAULT`；`thread_local` 防递归；**只在调用前打印**（拿不到返回值）；
- **不要改成 hook libc `open`**：会影响 bionic 命名空间解析，且与 [03-io-redirect.md](./03-io-redirect.md) 的 io 重定向打架。

## 硬约束 / 陷阱（速查）

- 新增 `.cpp` 必须同步改 `Bcore/box-native/src/main/jni/CMakeLists.txt` 的 `BOX_SYSCALL_SOURCES`（6 个显式列举）。
- **只插桩应用 SO**；系统库与框架目录（`/virtual/cache/`、`/virtual/system/`、`/files/.shim/`）排除。
- **按消费者插桩**是正确性要求不是优化；不要删 `is_syscall_intercepted` 判断、不要默认开 `instrument_all_sites_enabled()`。
- 加载完成判据用 `is_library_linked()`，不要按 maps 可执行段提前 patch。
- 四道校验顺序不能省；读内存一律 `read_self_memory`，别用 libc `read`。
- `mprotect` libc inline hook 默认关；`hooks/open.cpp` 默认不打日志。
- `kMaxSvcObservers=16` / `kMaxLibraryLoadObservers=4` 是定长表，加消费者前先确认容量。

## 延伸阅读

- [./02-hook-backend.md](./02-hook-backend.md) — `force_inline` 的 `mprotect.cpp:158` 使用点、Dobby instrumentation 与 `HookSlot` 的区别
- [./06-crc.md](./06-crc.md) — crc 注册的 8 个 svc 观察者、`on_library_loaded` 同步插桩、`collect_svc_site` 放行 `-1`
- [../../AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md) — §4.5 syscall 全量、§5.5-4.3 全量插桩致 AOB 失败实测
