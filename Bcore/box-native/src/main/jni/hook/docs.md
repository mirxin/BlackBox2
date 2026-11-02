# hook 模块注释中的「难以确认」项

本目录下的代码注释里有一部分内容**无法仅靠源码确认**——它们依赖第三方库
（Dobby / ByteHook / ShadowHook）的运行时行为、Android / bionic 版本的特定表现，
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

## 9. `g_inline_patched` 容量上限

- 注释结论：`hook_backend.cpp` 用固定 64 槽的 `g_inline_patched` 记录已 inline 补丁的
  地址（因 noexcept 路径不能用 vector）。force_inline 点是「个位数」，64 足够；记满后
  退化为「不再记录」，最坏只是重复尝试一次补丁。
- 待确认：若将来 inline 框架从默认 `kNone` 切到 Dobby/ShadowHook 并批量 hook 大量
  libc 符号，64 槽是否仍够用（目前默认只开 PLT 腿，此风险未发生）。

## 10. `force_inline` 退回 Dobby 的保底语义

- 注释结论：`force_inline` 点即使配置里 inline 腿为 `kNone` 也会退回 Dobby，因为
  execve / mprotect / `__loader_dl_iterate_phdr` 依赖进程级补丁，静默跳过会让路径翻译
  与反检测悄悄失效（`hook_backend.h`、`hook_config.h`）。
- 待确认：
  - 该「保底退回」在纯 shadowhook 配置下是否仍符合预期（退回的是 Dobby，而非
    ShadowHook）；
  - 三个强制安装点是否仍在当前业务代码里实际以 `force_inline=true` 调用。
