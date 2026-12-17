# 05 · syscall 观察点（`syscall/`）

> 本文讲 `Bcore/box-native/src/main/jni/syscall/`。一句话概括职责：**只做一件事 —— 把应用 SO 里的 `svc #0` 站点找出来，装上 Dobby instrumentation**。它不是「拦截 libc 的 syscall 包装函数」（那是 `io/` 用 PLT hook 做的），而是直接在应用自带 SO 的机器码里找 `svc` 指令、在指令执行前拿到寄存器上下文。

## 职责 / 定位

- **不碰 libc、不碰系统库**：`Syscall::is_system_library_path()` 排除 `libc.so` 等，应用调 `openat/read` 走的是 libc 内部的 `svc`，本模块**永不命中**；
- **只插桩应用 SO**（含 `libil2cpp.so`、游戏 Mod 的 so、检测方自带的探针 so）；
- 消费者通过 `Syscall::register_svc_observer(nr, observer)` 登记关心的 syscall 号，本模块据此决定哪些站点值得改写；
- 与 [02-hook-backend.md](./02-hook-backend.md) 的关系：本模块自己用 Dobby `DobbyInstrument` 而非 `Hook::install()`（instrumentation 与函数替换是两套 API），但 `mprotect.cpp` 的 libc inline hook 走 `Hook::install()` 且带 `force_inline = true`。

## 文件 → 职责

**1 个公共头 + 5 个 `.cpp`，`hooks/` 子目录已删除**：

| 文件 | 职责 |
|---|---|
| `syscall/syscall.h` | **唯一的公共头**，`class box::Syscall` 的静态成员：`MapsEntry` / `MemoryRangeState` / `CodePageProtection` / `ExecRange` 结构体、四个回调 typedef（`SvcObserver` / `LibraryLoadObserver` / `SyscallSiteVisitor` / `MapsVisitor`）、容量常量、`kAllExecutiveMemSyscallHook`、全部扫描/插桩 API、嵌套的 `class PatchGuard` 与 `class Hooks` |
| `syscall/BinarySyscallFinder.{h,cpp}` | **AArch64 指令识别**（`extern "C"` 的 C 接口，不是 class）：`search_syscall_buffer(const SvcCodeBuffer*, first, end, path, SvcCallback, userdata)` 逐条回调 `svc #0`，回溯 `x8` 的 `movz`/`movk`/`movn` 序列静态解出 syscall 号；解不出记 `-1`。另有 `is_control_flow_instruction` / `is_function_terminator` / 16 字节短函数判定 |
| `syscall/syscall_scan.cpp` | **机制层**：maps 解析（`Syscall::for_each_maps_entry`）、可执行区间枚举、`Syscall::scan_memory_range()` 分块扫描与 `kScanLookBehind` 回溯、`Syscall::read_self_memory()`、`Syscall::prepare_code_page_for_patch()`、`Syscall::is_library_linked()`、`is_framework_owned_directory()` |
| `syscall/syscall_hook.cpp` | **策略层**：`g_intercepted_syscalls[]` 位图分派、`Syscall::register_svc_observer()`、`hook_syscall_site()` 按消费者插桩、`on_syscall_instruction()` 唯一决策点、库加载监听（替换 linker 的 `__loader_dlopen` / `__loader_android_dlopen_ext`，返回后同步派发 observer，svc 扫描交给后台 worker）、`Syscall::register_library_load_observer()`、`Syscall::install_raw_syscall_hook()` / `Syscall::preload_init()` |
| `syscall/hooks.cpp` | **装配点**：只有 `Syscall::Hooks::install_hooks()` 一个函数 —— 编译期常量 `kAllExecutiveMemSyscallHook` 为真时，`mark_syscall_intercepted(__NR_mprotect)` + `install_mprotect_hook()`；否则直接 return |
| `syscall/mprotect.cpp` | **语义层**：`mprotect` 的 libc inline hook（`hooked_mprotect` / `Syscall::Hooks::install_mprotect_hook()` / `mprotect_hook_installed()` / `on_mprotect_syscall`）与 `scan_before_exec_grant()` |
| `syscall/logic.md` | 本模块的推理笔记（不是构建输入） |

> 旧路径 `syscall/syscall_scan.h`、`syscall/syscall_hook.h`、`syscall/hooks/hooks.h` 已并入 `syscall/syscall.h`；`syscall/hooks/hooks.cpp` → `syscall/hooks.cpp`；`syscall/hooks/mprotect.cpp` → `syscall/mprotect.cpp`；**`syscall/hooks/open.cpp` 整个文件已删除**（见下）。

### 分层单向（依赖方向不可倒）

```
   syscall/hooks.cpp + syscall/mprotect.cpp   语义：mprotect 扫描 / 观察者实现
          ▲ 登记 (register_svc_observer)
          │
   syscall/syscall_hook.cpp    策略：位图分派、按消费者插桩、加载监听
          ▲ 调用扫描 / 安装
          │
   syscall/syscall_scan.cpp    机制：maps、可执行区间、read_self_memory
          ▲ 找站点
          │
   syscall/BinarySyscallFinder.cpp   AArch64：svc #0 + 回溯 x8 (movz/movk/movn)
          │
   应用 SO 的 r-x 段（libc.so 等系统库被排除）
```

`syscall_scan.cpp` 不认识任何具体 syscall 号，`BinarySyscallFinder` 不认识任何策略；反过来 `hooks.cpp` / `mprotect.cpp` 不碰机器码。

## 安装策略：**只插桩「现在就有消费者」的号**

`syscall_hook.cpp:291` 的 `hook_syscall_site()` 是站点安装的唯一入口：

```cpp
bool hook_syscall_site(const char * /*source*/, int syscall_number, void *site) {
    if (site == nullptr) return true;
    // 只插桩「现在就有消费者」的号
    if (syscall_number < 0) return true;                          // 静态解不出号
    if (!Syscall::is_syscall_intercepted(syscall_number)) return true;  // 位图没登记 → 跳过
    if (!Syscall::is_syscall_instruction(site)) return true;      // 扫描到安装之间被改写过
    instrument_with_checks(site, on_syscall_instruction, "svc site", /*entry_symbol=*/false);
    return true;
}
```

- **`on_syscall_instruction()`（`syscall_hook.cpp:313`）是运行期唯一决策点**：读 `x8` → `is_syscall_intercepted(nr)` 快路径 → 分派给观察者；
- `g_intercepted_syscalls[kSyscallMaskBits/64]`（`syscall_hook.cpp:36`）是「哪些号有模块关心」的位图；`any_intercepted_syscall()`（`:77`）为 false 时**svc 站点**的扫描/插桩链路直接跳过（`Syscall::preload_init()` 里 `if (!any_intercepted_syscall()) return;`）；
- 但「要不要看加载结果」是另一件事：`load_tracking_needed()`（`:95`）= `any_intercepted_syscall() || any_library_load_observer()`。只要有注册了 `register_library_load_observer()` 的消费者（crc、LSPlt 后端），`dlopen`/`android_dlopen_ext` 入口的观察点就要装 —— 它不改 svc 字节，也不触发应用 SO 代码段扫描；
- **为什么不能全量插桩**：`DobbyInstrument` 会在站点处改写指令字节，而很多应用 SO 自带完整性校验或按字节特征（AOB / signature scan）定位函数。把 `libil2cpp.so` 里所有 `svc #0` 都改成跳板后，扫描直接找不到特征 —— 实测 Mod 报 **`"expected 1 match, found 0"`**，后续 patch 打在错位置，几秒后 **SIGSEGV**（AGENTS_MEMORY §5.5-4.3，0.8.4-W 实测）。被改写的号若没有消费者，运行期也是立刻返回 —— 纯收益为负。
- **固定「按消费者插桩」策略**：只给 `g_intercepted_syscalls` 位图里有的号装站点，`-1` 站点默认跳过。旧的 `instrument_all_sites_enabled()` 开关**已彻底删除**（连同它的 env 依赖），现在没有「全量插桩」这条路径可开。

**就绪判据 `Syscall::is_library_linked()`（`syscall_scan.cpp:851`）**：一次 `dl_iterate_phdr` 返回即视为加载结束。**不能按 maps 可执行段去 patch** —— 那时库可能还在自解密/自校验，改字节会把它改坏。

## 安装前四道校验：`instrument_with_checks`（`syscall_hook.cpp:189`）

```
 DobbyInstrument 之前 / 之后，全部串行在 PatchGuard / g_install_mutex 里
 ┌──────────────────────────────────────────────────────────────┐
 │ 1. 4 字节对齐：site 地址必须 4-byte aligned                  │
 │ 2. 16 字节窗口：kInstrumentPatchSize = 16 必须落在同一 r-x   │
 │    映射（Syscall::query_memory_range），不能跨 VMA            │
 │ 3. Syscall::prepare_code_page_for_patch(site)  (:930)        │
 │    预演 mprotect 加写权限并恢复；MAP_SHARED 只读页会 EACCES  │
 │    → 该页上所有站点直接放弃，不写坏                         │
 │ 4. PatchGuard 串行：DobbyInstrument 前后各 read_self_memory  │
 │    对比 4 字节；不一致 / 安装失败 → 静默撤销登记              │
 └──────────────────────────────────────────────────────────────┘
```

- **读内存一律 `Syscall::read_self_memory()`**（`syscall_scan.cpp:896`，raw `process_vm_readv`），**不用 libc 版** —— 本框架 hook 了 libc 的 `read`/`pread`，走 libc 会读到被伪装过的内容；
- `Syscall::scan_memory_range()`（`syscall_scan.cpp:1028`）**fail-closed**：区间必须无空洞、可读、（默认）可执行，否则一个站点都不扫；内部按 64KB 分块（`kScanChunk`），带 `kScanLookBehind = 64` 字节重叠窗口供跨块的 `x8` 回溯；
- **排除目录 `is_framework_owned_directory()`（`syscall_scan.cpp:109`）**：`/virtual/cache/`、`/virtual/system/`、`/files/.shim/`（按**目录**判定，不按文件名）。

## 观察者表与容量

| 常量 | 值 | 位置 | 说明 |
|---|---|---|---|
| `kMaxSvcObservers` | `16` | `syscall/syscall.h:57` | 表满 `register_svc_observer` 返回 `false` + `LOGW` |
| `kSyscallMaskBits` | `512` | `syscall/syscall.h:58` | 位图覆盖的 syscall 号上限 |
| `kMaxLibraryLoadObservers` | `4` | `syscall/syscall.h:59` | 库加载回调表（crc 的 `on_library_loaded` 占一格，见 [06-crc.md](./06-crc.md)） |
| `kAllExecutiveMemSyscallHook` | `true` | `syscall/syscall.h:63` | **编译期常量**，见下节 |

模块正常时**完全静默**（只留 `LOGE` 与真正异常的 `LOGW`），不要为了「看得见」在热路径加日志。

## `mprotect` 的 libc inline hook：编译期常量控制，没有运行期开关

- `Syscall::Hooks::install_hooks()`（`syscall/hooks.cpp:12`）第一句就是 `if constexpr (!Syscall::kAllExecutiveMemSyscallHook) return;` —— 现在 `kAllExecutiveMemSyscallHook = true`（`syscall/syscall.h:63`），所以 **mprotect inline hook 与 svc 级 `__NR_mprotect` 监听都是无条件装的**；
- 安装点在 `syscall/mprotect.cpp:103`（`install_mprotect_hook()`），`Hook::Install request` 的字面量在 `:134-142`，`force_inline = true`（`:143` 调 `Hook::install(request)`）；
- **旧的运行期开关已全部删除**：`Syscall::set_all_executive_mem_syscall_hook(bool)` / `is_all_executive_mem_syscall_hook_enabled()` / `set_exec_mem_hook_installer()` / `ExecMemHookInstaller` 类 / `box_vm_set_all_executive_mem_syscall_hook()` / `box_vm_is_all_executive_mem_syscall_hook_enabled()` 全部不存在。要改行为只能改 `kAllExecutiveMemSyscallHook` 这个 `static constexpr bool` 重编；
- `Syscall::Hooks::install_mprotect_hook()` 幂等（先 `Hook::slot_available(g_mprotect)`）+ 先 `dlsym(RTLD_DEFAULT,"mprotect")` + 用 `Syscall::query_memory_range` 校验目标页可执行，才下补丁；
- `hooked_mprotect` 里裸 `syscall(__NR_mprotect, ...)` 兜底；`mprotect.cpp` **不再自己拿 `PatchGuard`** —— `Hook::install()` 的 inline 分支已经拿锁，重复取会自死锁；
- `scan_before_exec_grant()`（`mprotect.cpp:29`）同样以 `if constexpr (!kAllExecutiveMemSyscallHook) return;` 开头，在授可执行权限前先扫一遍该区间的 svc 站点。

## `hooks/open.cpp` —— 已删除，不是「空壳保留」

- open 文件打印能力（`install_open_log()`、`__NR_openat` / `__NR_openat2` 观察者）已**整体移除，文件本身也不存在了**：它会为打印而给应用 SO 的 openat 站点插桩，破坏应用自带的完整性校验 / AOB 特征扫描。生产环境本就该静默。
- **不要改成 hook libc `open`**：会影响 bionic 命名空间解析，且与 [03-io-redirect.md](./03-io-redirect.md) 的 io 重定向打架。
- 因此 `BOX_SYSCALL_SOURCES` 现在只有 5 个 `.cpp`，装配点 `Syscall::Hooks::install_hooks()` 里也只剩 mprotect 一项。

## 硬约束 / 陷阱（速查）

- 新增 `.cpp` 必须同步改 `Bcore/box-native/src/main/jni/CMakeLists.txt` 的 `BOX_SYSCALL_SOURCES`（**5 个**显式列举：`BinarySyscallFinder.cpp`、`syscall_scan.cpp`、`hooks.cpp`、`mprotect.cpp`、`syscall_hook.cpp`）。
- **只插桩应用 SO**；系统库与框架目录（`/virtual/cache/`、`/virtual/system/`、`/files/.shim/`）排除。
- **按消费者插桩**是正确性要求不是优化；不要删 `is_syscall_intercepted` 判断（`instrument_all_sites_enabled()` 已不存在）。
- 加载完成判据用 `Syscall::is_library_linked()`，不要按 maps 可执行段提前 patch。
- 四道校验顺序不能省；读内存一律 `read_self_memory`，别用 libc `read`。
- `kAllExecutiveMemSyscallHook` 是**编译期常量**；不要试图加回 `set_all_executive_mem_syscall_hook` 之类的运行期开关。
- `kMaxSvcObservers=16` / `kMaxLibraryLoadObservers=4` 是定长表，加消费者前先确认容量。
- `Syscall::for_each_maps_entry(MapsVisitor visit, void *context)` 只接受**函数指针 + `void *context`**（`using MapsVisitor = bool (*)(const MapsEntry &, void *)`）；`std::function` 版本已删除，新的遍历者请写具名 static 函数 + context 结构体。

## 延伸阅读

- [./02-hook-backend.md](./02-hook-backend.md) — `force_inline` 的 `mprotect.cpp:141` 使用点、Dobby instrumentation 与 `Hook::Slot` 的区别
- [./06-crc.md](./06-crc.md) — crc 注册的 svc 观察者、`on_library_loaded` 同步插桩、`collect_svc_site` 放行 `-1`
- [../../AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md) — §4.5 syscall 全量、§5.5-4.3 全量插桩致 AOB 失败实测
