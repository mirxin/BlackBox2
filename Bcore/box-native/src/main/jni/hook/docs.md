# hook 模块注释中的「难以确认」项

本目录下的代码注释里有一部分内容**无法仅靠源码确认**——它们依赖第三方库
（Dobby / ByteHook / ShadowHook / LSPlt）的运行时行为、Android / bionic 版本的特定表现，
或具体的线上崩溃案例。这些注释在精简时保留了原结论，但把出处与存疑点集中记录在此，
方便后续用真机 / 日志复核。

> 说明：注释里凡写到「Android 16 bionic」「errno 40/41/42」「4KB 页约 256 点」等
> 具体数字，均来自当时作者手上的资料或复现，**未经本仓库 CI 验证**。

---

## 1. Dobby 补丁长度（arm64）

- 注释结论：`trampoline_patch_size` 返回 12 字节（|from-to|<4GB，[adrp,add,br]）
  或 16 字节（否则 [ldr,br,literal]），须与 Dobby `GenerateNormalTrampolineBuffer`
  的判断保持一致（`dobby_backend.h`）。
- 待确认：
  - 不同 Dobby 版本（含本仓库 vendored 的那一版）是否仍用同样的阈值与指令序列；
  - 是否存在该版本对特殊指令（pac/bti、额外 NOP padding）的例外导致实际写入更长。

## 2. `has_room_for_patch` 的真实崩溃案例

- 注释结论：Android 16 bionic 上 `symlink` 仅 12 字节，紧随其后 `sysconf` 860 字节，
  16 字节补丁会覆盖 `sysconf` 入口，导致下一次 DobbyHook 内部调用 `sysconf` 时 SIGILL
  （`dobby_backend.h` / `dobby_backend.cpp`）。
- 待确认：
  - 该案例是否确实在目标 Android 版本复现（非推测）；
  - bionic 符号布局是否随安全补丁变动（同一 Android 大版本不同小版本可能不同）。

## 3. ShadowHook island 容量与 errno

- 注释结论：arm64 island 内存池在 4KB 页约 256 个 hook 点、16KB 页约 1024 个；
  空间耗尽返回 errno 40/41/42（`hook_config.h`、`shadowhook_backend.cpp`
  的 `log_hook_failure`）。
- 待确认：
  - 上述「平均」数字是否为经验值，是否随 ShadowHook 版本 / 页大小精确成立；
  - errno 40/41/42 的确切含义是否对应当前 vendored 版本的
    `SHADOWHOOK_ERRNO_HOOK_ISLAND_*`（`EXIT/ENTER/REWRITE`），建议对照
    `shadowhook.h` 的 `SHADOWHOOK_ERRNO_*` 枚举逐项核对。

## 4. ShadowHook 入口写入长度（4 字节相对跳转）

- 注释结论：ShadowHook 在 arm64 上只在入口写一条 4 字节相对跳转，由 island 里的
  绝对跳转做二级跳，因此对被 hook 函数长度要求比 Dobby 宽松（`hook_config.h`、
  `shadowhook_backend.h`）。
- 待确认：该描述是否准确对应本仓库使用的 ShadowHook 版本与 arm64 实现路径
  （不同版本/架构行为可能不同）。

## 5. ByteHook MANUAL 模式与 AUTOMATIC 的互斥假设

- 注释结论：若进程里已有人用 AUTOMATIC 模式初始化过 ByteHook
  （Java 层或另一模块），则 GOT 里写的是 hub trampoline，本项目继续装会撑满帧栈，
  故 PLT 侧整体退让（`bytehook_backend.cpp` 的 `ensure_initialized`）。
- 待确认：
  - 本进程是否真的存在其它 ByteHook 初始化方（目前是纯 native preload 场景，
    此分支大概率为防御性代码，实际未必触发）；
  - `bytehook_get_mode()` 在「别人已 init」时的返回值是否确实为 AUTOMATIC，
    还是可能为其它未知模式（代码里用 `automatic` / `unknown` 二分，未见穷举）。

## 6. ByteHook 忽略名单匹配语义

- 注释结论：`bytehook_add_ignore` 传 basename 即可，`bh_linker_elf_is_match()` 在 64 位
  上对不含 `/` 的名字用 ends_with 匹配，故同一份库解包到不同目录（APK lib 目录、
  `/files/.shim/`）都会被一并忽略；返回 0 才算成功，非 0 都是 IGNORE(25)
  （`bytehook_backend.cpp`）。
- 待确认：
  - ends_with 语义是否对「同名但不同内容」的库产生误伤（例如宿主恰好也有一个
    同名 .so 不想忽略，却因 basename 一致被忽略）；
  - IGNORE(25) 的编号是否与当前版本一致。

## 7. `caller_is_guest_so` 与 syscall 模块判据的同步约定

- 注释结论：`bytehook_backend.cpp` 的 `caller_is_guest_so` 与
  `syscall/syscall_scan.cpp` 的 `is_app_so_path()` / `path_has_shared_object_suffix`
  必须保持判据一致，且后缀规则只接受 `foo.so` 与 `foo.so.N(.N)`
  （`libfoo.so.bak` 不算）。
- 待确认：
  - 两边是否真的同步更新（改一处容易漏改另一处）；
  - 系统前缀 / 框架自有目录列表（`/apex/`、`/virtual/cache/`…）是否覆盖目标 ROM
    的全部路径（厂商定制路径可能漏网）。

## 8. dladdr 用于补丁越界判定的可靠性

- 注释结论：`has_room_for_patch` 用 `dladdr` 检查补丁最后一个字节是否仍落在同一
  符号内，来避免写坏相邻函数（`dobby_backend.cpp`）。
- 待确认：
  - `dladdr` 对 inline / 短符号边界的解析是否在所有目标 bionic 版本都可靠
    （某些版本对符号 size 填充为 0 会导致误判）；
  - `dli_saddr != target` 的「符号起点」判定在 thumb / 对齐异常下是否充分。

## 9. `g_entries` 容量与「记录是否可信」

- 现状：`hook_backend.cpp` 用**定长开地址哈希**记录入口状态（因 noexcept 路径不能用
  vector）：`kEntryCapacity = 1024`（2 的幂）、单键探测上限 `kEntryProbeLimit = 64`，
  槽里存 `地址 | EntryMark`，0 表示空槽。函数入口至少 4 字节对齐，低 2 位放标记：
  `kOurs` = 本项目补丁已落到该入口，`kForeign` = 入口已不是原始字节但不是我们改的。
- 历史结论已被证伪：旧版是固定 64 槽的定长数组，注释当时写「force_inline 点是个位数，
  64 足够；记满后退化为不再记录，最坏只是重复尝试一次补丁」。实际配置里
  `kInlineFramework = kShadowhook` + `kPltFramework = kBytehook` 时，io 一张表就有
  ~100 个符号，64 槽必然溢出，而「记不住」的后果不是「重复补一次」，而是
  **PLT 腿把 dlsym 到的入口当成原始实现发布**，替换实现一转发就跳回自己 ——
  0.8.9 启动即 SIGSEGV（`hooked_pread` 无限自递归，512 帧后 sp 撞 guard page）的成因。
- 现在的降级语义：探测链用尽（说明哈希冲突异常或表满）时置
  `g_entry_record_complete = false`（单调不可逆）。此后 `target_may_be_rewritten()`
  恒为 true —— PLT 腿不发布原始实现，替换实现退回裸 syscall。宁可丢转发目标，也不能
  让转发跳回自己。
- `kForeign` 的用途：`patch_inline_once()` 命中它就直接报 `kHookedByOther`，不再往入口
  上再写一遍补丁（那会把别人的 trampoline 写坏）。`install_inline_leg()` 也只认
  `kInstalled` / `kAlreadyHooked`，`kHookedByOther` 不算成功。
- 待确认：
  - 真机上 `dlsym("pread")` 与 `dlsym("pread64")` 是否落在同一地址（NDK libc.so stub
    里是两个相距 8 字节的导出槽，但 bionic `SYSCALLS.TXT` 的 `pread64|pread(...) lp64`
    让二者共用实现体）。若同址，则同一入口会被两条 HookSpec 各安装一次，靠
    `lookup_entry() == kOurs` 命中 `kAlreadyHooked` 收敛；
  - 1024 槽的实际负载率（io ~100 + hide/crc/syscall 十余个，理论 <15%），以及 64 次
    探测上限是否需要按真机地址分布调整。

## 10. inline 槽位是必配项

- 结论：`InlineFramework::kNone` 只作为「`hook_config.h` 被改错」的哨兵 ——
  `log_backend_config()` 打一条 `LOGE`，`install()` 一律返回未安装。不再有「纯 PLT
  配置下 `force_inline` 点退回 Dobby」这条隐式路径（`force_inline_framework()` /
  `force_inline_backend_name()` 已删除）。理由：静默退回会让日志里出现与配置不符的
  `libdobby.so`，也掩盖了配置错误本身。
- 当前 `force_inline=true` 的调用点（3 处）：`syscall/hooks/mprotect.cpp:158`、
  `hide/phdr_hider.cpp:183`（`dl_iterate_phdr`）与 `:216`
  （`__loader_dl_iterate_phdr` 保底）。`io/io_install.cpp` 里目前**一条都没有**
  （`getdents64` :68 与 `execve` :165 都是 `false`）。
- 待确认：上述 3 处是否仍覆盖全部需要进程级生效的路径；`io` 表其余按钮
  （`open`/`stat`/`readlink`/`chdir`…）是否真的只经 GOT 调用。

## 11. inline 安装结局（`InlineOutcome`）与「原始实现不能是入口地址」

- 事故：0.8.9 配置 `kInlineFramework = kShadowhook` + `kPltFramework = kBytehook` 后，
  冷启动在 `handleBindApplication` 之后立刻 `SIGSEGV (SEGV_ACCERR)`，512 帧全部落在
  `libvmpreload.so` 的 `hooked_pread`，`sp` 每帧固定减 0x50 —— 替换实现在无限自递归。
- 机制：`hooked_pread` 的转发目标是 `g_pread.get()`。一旦这个槽里被写进「函数入口
  地址本身」，`blr` 就跳回替换实现自己。旧代码里有两个来源会写进去：
  1. `install_inline()` 返回 `bool`，把「库报错」和「同一入口已装过、这次没拿到
     转发目标」混成同一个 `false`，`install()` 据此认为入口未被改写，于是 PLT 腿
     照常 `publish(dlsym 入口)`；
  2. `shadowhook_install()` / `dobby_install()` 只判 `original == nullptr`，没判
     `original == request.target`（库把入口原样回填）。
- 修复分四层：
  - `hook_backend.h` 的 `InlineOutcome{kFailed, kInstalled, kAlreadyHooked,
    kHookedByOther}` 把「有没有装上」和「入口是不是原始字节」分开表达；
  - `shadowhook_install()` 把 `HOOK_DUP`/`DUP`/`HOOK_MULTI_DUP` 与 `MODE_CONFLICT`、
    「入口回填」一律归为 `kHookedByOther`（这些错误都没法证明链上那层就是我们自己的
    替换实现，因此不能让 `force_inline` 点据此跳过保底路径）；只有分发器自己记录命中
    `kOurs` 时才报 `kAlreadyHooked`；
  - `dobby_install()` 对 `original == request.target` 回滚并报 `kHookedByOther`；
  - `bytehook_install()` 在 `publish` 前拒绝 `target == replacement`（兜底）。
- `install_plt_leg()` 用 `target_may_be_rewritten()`（记录命中 `kOurs`/`kForeign`，
  或记录不完整）判定是否把 `publish` 置空：两条腿不会在同一次安装里都落地，所以普通
  符号走到 PLT 腿时入口一定还没被我们改过；只有「别的框架先占了」或「记录不可信」才
  需要放弃发布。
- 待确认：`kHookedByOther` 下调用方行为 —— 该地址的替换实现此后只能走裸 syscall，
  语义应当正确，但需真机日志确认没有功能退化（尤其 crc 的内存清洗）。

## 12. 「PLT 优先」后的覆盖缺口

- 默认配置（`kShadowhook` + `kBytehook` + `kPltScopeAll`）下，普通符号只装 PLT，
  inline 仅用于 `force_inline` 点与 PLT 不可用时的整表兜底。因此以下类别的调用点
  若没被点名，会静默漏拦截：
  - libc 内部互相直接调用（`readdir` → `getdents64`、`system`/`popen` → `execve`）；
  - 调用方 `dlsym` 得到的函数指针（不经过 GOT）；
  - 宿主进程自身与系统库中、GOT 未被覆盖的调用（`kPltScopeAll = false` 时更明显）。
- 当前已知的 `force_inline` 清单（3 处）：`syscall/hooks/mprotect.cpp:158` 的
  `mprotect`、`hide/phdr_hider.cpp:183` 的 `dl_iterate_phdr` 与 `:216` 的
  `__loader_dl_iterate_phdr` 保底。`io_install.cpp` 的 `getdents64`（:68）与
  `execve`（:165）目前都是 `false`。
- 待确认：`io` 表里其余按钮（`open`/`stat`/`readlink`/`chdir`…）是否真的只经 GOT
  调用。bionic 内部实现之间（例如 `fopen` → `open`、`stat` → `statx`）是直接 `bl`，
  若这些内部路径对访客有语义影响，需要再补 `force_inline` 项或改回全量 inline。

## 13. LSPlt 后端（`hook/lsplt/lsplt_backend.cpp`）

- 现状：`PltFramework::kLsplt` 时，`install_plt_leg()` 走 `lsplt_install()`。与 ByteHook
  的最大差异是**没有 dl-init/dl-fini 监视** —— LSPlt 只在 `CommitHook()` 那一刻扫描已
  映射的 ELF。因此本后端在 `prepare()` 里注册
  `box::syscall_hook::register_library_load_observer()`，每次 dlopen 返回点重新扫描并提交
  一次；`syscall_hook.cpp` 的 `load_tracking_needed()` 就是为它把「要不要看加载结果」从
  「有 svc 消费者」放宽成「有 svc 消费者**或**有加载观察者」的地方。
- 两段式 API：`RegisterHook()` 只入 `std::list`，`CommitHook()` 才真改 GOT，`*backup`
  只有提交后才有值。本项目一律传 `backup = nullptr`（原始实现来自调用方 dlsym），
  也就不需要 `InvalidateBackup()`。
- 定位是 `(dev, inode)` 而不是名字：`callee` 字段对 LSPlt 完全无效，`kPltScopeAll = false`
  时后端自己按 basename 过 `is_app_so_path()`。自己维护 `KnownElf` 表（`dev`/`inode`/
  `start` + 每个 hook 两个位：`registered` 已提交成功、`pending` 已交给 LSPlt 但未确认），
  同一个 inode 的 `start` 变了就认为被 dlclose 后重新 dlopen 过，两个位图一起清空重登记。
- **为什么是两个位图**：`CommitHook()` 内部 `DoHook(list&)` 每处理完一条就把它从队列里
  `erase`，不管整体提交成没成功。只记 `registered` 会在提交失败时把那些组合永久漏掉
  （队列里已经没了，位图又说「登记过」），所以要先写 `pending`，`CommitHook()` 返回
  true 才并进 `registered`，失败就丢掉 `pending`、下一次加载重登记。重登记是幂等的：
  `DoHook(addr)` 只在槽值不等于 callback 时才写。
- 已知副作用：LSPlt 打补丁前会把目标映射段用 `mremap(MREMAP_DONTUNMAP)` 搬成匿名副本，
  于是被 hook 的 so 的代码页**不再是文件页**（path 仍是原来的）。若哪天有逻辑靠
  `/proc/self/maps` 的 inode 与磁盘文件比对（自校验 / 完整性检查），LSPlt 与 ByteHook
  的表现会不同。
- 待确认：
  - 每次 so 加载都做一次全量 `MapInfo::Scan()` + `CommitHook()` 的实际耗时（注释按毫秒级
    估计，未在低端机实测）；若热点路径（`dlopen` 频繁的插件加载）有卡顿，需要改成
    「只对新出现的 (dev, inode) 提交」；
  - `kMaxKnownElves = 128` / `kMaxPendingHooks = 256` 的实际利用率，以及表满时的
    `LOGW`/`LOGE` 是否会在真实进程里刷屏；
  - LSPlt 2.1（2023-03 后未再发布）在 Android 16 上是否仍能正确解析 `.relr.dyn` /
    新 linker 的 soinfo 布局（它自己扫 ELF 段，不走 linker 私有结构，风险较低但未实测）。
