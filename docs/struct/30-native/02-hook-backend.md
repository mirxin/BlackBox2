# 02 · Hook 机制层（`hook/`）

> 本文讲 `Bcore/box-native/src/main/jni/hook/`：与业务无关的 Hook 基础设施。`io/` / `hide/` / `syscall/` / `crc/` 都只写 `HookSpec` 表，不直接碰 Dobby / ByteHook / ShadowHook。属 Native 层的「机制层」，上承 [01-overview.md](./01-overview.md) 的 `prepare()`，下接各业务模块。

## 职责 / 定位

- 把「符号解析 → 补丁空间检查 → trampoline 发布 → 后端分发」收成一套机制；
- 业务层只提供 `HookSpec`（符号名 / 替换实现 / `HookSlot` / `force_inline`）；
- 三个第三方后端（Dobby / ByteHook / ShadowHook）**无条件编译链接进 `libvmpreload.so`**，谁真的下 hook 由 `hook_config.h` 的编译期常量决定。

## 文件 → 职责

| 文件 | 职责 |
|---|---|
| `hook/hook_slot.h` | `HookSlot<Fn>`：`publish(trampoline)` / `get()`。**单个 `std::atomic<Fn>`**（不再用「bool 已发布 + 指针」两变量，否则读者能读到 available 却拿到空指针）；`publish` 用 CAS **只认第一次**（PLT 后端按 ELF 重复回调）；未发布时 `get()` 返回 `nullptr`，调用方走裸 syscall |
| `hook/hook_once.h` | `InstallOnce`：`begin()` / `finish()` / `done()` / `started()`。区别于 `std::call_once`：允许「正在安装」与「已完成」区分，安装期重入不会死锁 |
| `hook/hook_config.h` | **唯一后端开关**：`config::kInlineFramework`（`kNone`/`kDobby`/`kShadowhook` 单选）+ `config::kPltFramework`（`kNone`/`kBytehook`）+ `kPltScopeAll` |
| `hook/hook_backend.{h,cpp}` | **后端分发器**：`install(HookInstall)` 按 `force_inline` / 常量决定走哪条腿；**PLT 优先、inline 兜底**。含 `HookInstall` / `InstallResult` / `InlineOutcome`、配置查询函数、`g_inline_patched` 补丁记录 |
| `hook/dobby/dobby_backend.{h,cpp}` | inline 后端 A：`trampoline_patch_size` / `has_room_for_patch` / `dobby_install`（补丁空间检查、无 trampoline 回滚） |
| `hook/shadowhook/shadowhook_backend.{h,cpp}` | inline 后端 B：`shadowhook_prepare`（`shadowhook_init(MULTI)`，`call_once`）/ `shadowhook_ready` / `shadowhook_install`（`shadowhook_hook_func_addr_2` + `SHADOWHOOK_HOOK_WITH_MULTI_MODE`；按 errno 分类打日志：island 耗尽 40/41/42、DUP 20/36、MODE_CONFLICT 43） |
| `hook/bytehook/bytehook_backend.{h,cpp}` | PLT/GOT 后端：`shadowhook_prepare()` + `bytehook_init(MANUAL)` + `bytehook_hook_partial(all)` 长期任务 |
| `hook/self_libraries.h` | `kSelfLibraries[]` + `is_self_library(basename)`：**注入库名单唯一来源**，被 `syscall/syscall_scan.cpp` 的 `is_injected_library_name()`、`hide/phdr_hider.cpp` 的 `needs_disguise()`、PLT 腿的 `bytehook_add_ignore` 共用 |
| `hook/libc/libc_hook.{h,cpp}` | `Installer`：`dlopen("libc.so")` + `dlsym`、函数过短放弃、无 trampoline 回滚。纯 inline 配置下**同地址去重**（arm64 上 `stat64`/`creat64`/`scandir64` 常与基础符号同地址，重复补丁会失败）；有 PLT 腿时原样放行（别名对应不同 GOT 槽，必须逐个装） |
| `hook/README.md` / `hook/docs.md` | 机制层自带的设计说明（`docs.md` §9/§11/§12 讲 `InlineOutcome` 与 0.8.10 事故） |

## 两个独立槽位、三个后端

**没有构建参数**。Dobby / ByteHook / ShadowHook 三个库无条件编译并链接进 `libvmpreload.so`；谁真的下 hook 由 `hook_config.h` 的常量决定：

```cpp
namespace box::hook::config {
enum class InlineFramework { kNone, kDobby, kShadowhook };  // 单选
enum class PltFramework    { kNone, kBytehook };            // 单选
inline constexpr InlineFramework kInlineFramework = InlineFramework::kDobby;   // hook_config.h:19
inline constexpr PltFramework    kPltFramework    = PltFramework::kBytehook;  // hook_config.h:27
inline constexpr bool            kPltScopeAll     = true;                     // hook_config.h:43
}
```

> **⚠️ 与 AGENTS_MEMORY.md 的偏差（以源码为准）**：AGENTS_MEMORY.md §4.2.1 / §8 记录的默认值是
> `kNone + kBytehook`（并称 `6f692e0`/0.8.10 「改回 kNone」、`9afba2c`/0.8.8 的 kDobby 「已回滚」），
> **该知识库条目已过时、落后于当前仓库 HEAD（6014a55 0.8.21）**。当前源码与 HEAD 均为
> `kDobby + kBytehook`（`git diff hook_config.h` 为空，`git show HEAD:...hook_config.h` 同值），
> 即**两腿都开**。但「两腿都开」≠「每个符号都跑 inline」—— 有效行为见下一节：**PLT 优先、inline 兜底**，
> 普通路线仍然不跑 inline。这也是 `hook_config.h:29-38` 注释写「两个都配（当前默认）」的含义。

**为什么 inline 是单选枚举而不是两个 bool**：Dobby 与 ShadowHook 做的事完全重叠 —— 都改写同一个函数入口的头几个字节跳进替换实现，两条同时开只会互相覆盖对方的补丁（后装的那个看到入口已是跳转指令，要么失败要么把前者的 trampoline 写坏）。因此是「inline 槽位选一个实现」，**不是**「两个独立开关」。

`hook_backend.h` 把它们包装成 `uses_inline_hook()` / `uses_plt_hook()` / `uses_both_legs()` / `plt_scope_all()` / `inline_backend_name()` / `plt_backend_name()` / `backend_name()` / `force_inline_framework()`，业务层只读这几个函数。

| 配置 | 行为 |
|---|---|
| `kInlineFramework=kNone` + `kPltFramework=kNone` | 什么都不装 |
| `kInlineFramework=kDobby`，PLT=`kNone` | 老的 dobby 行为：进程级全拦截，改系统库代码页 |
| `kInlineFramework=kShadowhook`，PLT=`kNone` | 同上换 ShadowHook：arm64 入口只写 4 字节，短函数也能打（`has_room_for_patch` 的 12/16 字节限制消失），但受 island 池上限约束 |
| **`kDobby` + `kBytehook`（当前 HEAD 默认）** | **PLT 优先、inline 兜底**：普通符号只装 PLT；inline 只用于 `force_inline` 点与「PLT 腿不可用」时的整表回退。见下节 |

### 「PLT 优先、inline 兜底」决策流程

`hook_backend.cpp` 的 `install(HookInstall)`（`6f692e0` 起的顺序）：

```
                    install(HookInstall req)
                              │
              ┌───────────────┴───────────────┐
              │ req.force_inline ?             │
              └───────┬───────────────┬───────┘
                    yes│               │no（普通符号，绝大多数）
                       │               ▼
                       │      uses_plt_hook() ?
                       │        ┌──────┴──────┐
                       │      yes│            │no / 未配置
                       │        ▼            │
                       │  install_plt()      │
                       │  plt_registered ?   │
                       │   ┌────┴────┐       │
                       │  yes│      │no      │
                       │   ▼        ▼        │
                       │ return  apply_inline(config::kInlineFramework,...)  ← 整表兜底
                       │  (PLT  (PLT 未配置 / init 失败 / 模式冲突 / 任务登记失败)
                       │  成功)   g_plt_fallback_logged 只打一次 LOGW
                       ▼
          apply_inline(force_inline_framework(), ...)
          只走 inline、直接返回，不碰 PLT
          （inline 槽为 kNone 时 force_inline_framework() 退回 Dobby，绝不静默跳过）
```

`hook_config.h:29-40` 的原文语义（务必连同读）：

- **两腿都配（当前默认）时 inline 只用于两种情况**：① 单次安装带 `force_inline` —— 该点必须进程级生效，只走 inline；② PLT 腿不可用（init 失败 / 模式冲突 / 任务登记失败）—— 整张表退回 inline，避免「PLT 没起来 → 全部 hook 静默失效」。
- **不全量叠加**的原因：`io/io_install.cpp` 一张表 ~100 个符号，全量 inline 会改写大量 libc 代码页并耗尽 ShadowHook 的 island 池（每 ELF 约 256 点）。
- **取舍 / 代价**：PLT 盖不到「库内直接调用 / dlsym 得到的函数指针」，这类点必须自己标 `force_inline`。
- **顺序约束**：同一符号两条腿都落地时 **inline 必须先于 PLT**，且 **PLT 不得把已被改写的入口当原始实现发布**（否则替换实现转发即跳回自己，无限递归）。当前 PLT 优先的写法天然满足，因为两条腿不会在同一次安装里都生效。

**`force_inline` 的保底**：`execve` / `mprotect` / `__loader_dl_iterate_phdr` 三处必须进程级生效。inline 槽位为 `kNone` 时这类安装会退回 **Dobby**（`force_inline_framework()`），不是静默跳过 —— 静默跳过的后果是路径翻译和反检测悄悄失效，比多载入一份 Dobby 糟得多。这也解释了为什么纯 PLT 配置下日志里仍会出现 `libdobby.so`。

**`force_inline` 当前使用点**（PLT 腿覆盖不到）：

| 位置 | 符号 / callee | 为什么 |
|---|---|---|
| `syscall/hooks/mprotect.cpp:158` | `mprotect` | 授可执行权限的调用可能来自任何 ELF |
| `hide/phdr_hider.cpp:210` | `dl_iterate_phdr` | 模块枚举过滤必须进程级生效 |
| `hide/phdr_hider.cpp:242` | `__loader_dl_iterate_phdr`，`callee = "ld-android.so"` | 符号在 linker 里不在 libc 里，PLT 腿按 callee 解析不到 |

⚠️ `io/io_install.cpp` 里现在**一条 `force_inline` 都没有**：`getdents64`（`:70`）与 `execve`（`:166-167`）都被 `6f692e0` 改成 `false`。后果：`readdir` → `getdents64` 与 `system`/`popen` → `execve` 的 libc 内部直接调用**不再被自动覆盖**，只有访客 so 走 GOT 的调用会被拦。

### 不做构建参数的理由

`io/exec_shim.cpp` 的 `kShimLibraries` 是固定清单；参数化后 Gradle 属性与 CMake 缓存一旦不同步，就会出现「链接了却没解包」或「解包了却没链接」——这类失败只在访客进程里炸（`exit 127`），排查成本远高于收益。三个库都是 prefab AAR，打包成本一次性付出，关掉某条腿只省几十毫秒初始化。

## 关键数据结构

```cpp
// hook_backend.h
struct HookInstall {          // 7 个字段
    const char *symbol;       // libc 符号名
    const char *callee;       // PLT 腿的调用者 ELF 限定（nullptr = all）
    void       *target;       // dlsym 得到的入口
    void       *replacement;  // 替换实现 hooked_*
    HookSlotFn  publish;      // 发布 trampoline 到 HookSlot 的回调
    void       *context;
    bool        force_inline; // 只走 inline
};
struct InstallResult {
    bool installed, inline_installed, plt_patched, plt_registered;
    bool duplicate, conflict, published;   // 后三者见 §5.2.1
};
enum class InlineOutcome { kFailed, kInstalled, kAlreadyHooked, kHookedByOther };
constexpr bool entry_may_be_rewritten(InlineOutcome o) { return o != kFailed; }
```

- **`HookInstall::inline_already_installed` 已删除**：它只能表达「这是别名」，表达不了「上次真的补成功」，据此跳过会让失败过的补丁永不重试。现在 `install()` 无条件在 `inline_framework != kNone && !already_patched` 时尝试 inline（已补过的地址直接归 `kAlreadyHooked`）。`libc::Installer::Resolved` 于是只剩 `address` 一个字段，纯 inline 配置下拒绝重复地址、有 PLT 腿时原样放行。
- **`InlineOutcome`：把「装没装上」和「入口是不是原始字节」分开**。`kFailed`（入口仍是原始字节）/ `kInstalled`（本次补上，已发布原始实现）/ `kAlreadyHooked`（入口已是改写状态、链上是我们自己）/ `kHookedByOther`（入口已是改写状态但不是我们改的）。**不要把它退回成 `bool`**：旧接口把「库报错」和「同一入口已装过、这次没拿到转发目标」混成同一个 `false`，`install()` 于是认为入口未改写，转头让 PLT 腿 `publish(dlsym 入口)` —— 替换实现转发即跳回自己，无限递归（`0.8.10` 冷启动 SIGSEGV 的实测成因，512 帧全在 `hooked_pread`）。各后端归约：ShadowHook 的 `HOOK_DUP`/`DUP`/`HOOK_MULTI_DUP`/`MODE_CONFLICT` 与「`orig_addr == target`」→ `kHookedByOther`；Dobby 的 `original == request.target` → `DobbyDestroy` + `kHookedByOther`；`bytehook_install()` 兜底拒绝 `target == replacement` 的发布。
- **`g_inline_patched`：谁补过入口由分发器自己记**（`hook_backend.cpp` 匿名命名空间）。现为**定长开地址哈希**：`kInlinePatchCapacity = 1024`（2 的幂）、`kInlineProbeLimit = 64`、`std::atomic<void *> g_inline_patched[1024]`（`nullptr` = 空槽，从不删除），哈希 `value = (uintptr_t)target >> 2; value ^= value >> 17; value *= 0x9e3779b97f4a7c15ULL; index = (value >> 40) & 1023`。`was_inline_patched()` 线性探测遇空槽即判不存在，`mark_inline_patched()` 用 CAS 抢槽。**为什么从「64 槽定长数组」改成哈希（0.8.10 事故）**：旧配置 `kShadowhook + kBytehook` 下 io 一张表 ~100 个符号，64 槽必然溢出；「记不住」的真实后果不是「重复补一次」，而是 PLT 腿发布入口地址 → `hooked_pread` 从 `g_pread` 拿到自己 → 512 帧后 sp 撞 guard page（`SEGV_ACCERR`）。现在探测链用尽时 `g_inline_record_complete.exchange(false)`（单调不可逆）+ 一条 LOGW，此后一律按「入口可能已改写」处理（不发布原始实现，转发退回裸 syscall）。**不要再加回「记满就静默 return」**。

### §5.2.1 风险：`InstallResult.duplicate` / `conflict` 是从未实现的字段

`hook_backend.h:105` 的注释声称「同一 (symbol, callee) 的重复安装由 `install()` 的 `g_install_records` 去重：同一替换实现再装 → 复用结果并置 `duplicate`，不同替换实现 → 拒绝并置 `conflict`」，`InstallResult`（`:140`）也确有这两个字段。但 **`g_install_records` 在全仓库只有这一行注释，没有任何 .cpp 定义它**；`duplicate` / `conflict` **从未被写为 true**。

后果：重复安装同一个 (symbol, callee) 不会去重，会静默创建第二个 ByteHook 任务（不改 GOT，只在回调报 `GOT_VERIFY` 失败）。当前没有业务代码依赖它（io 表里没有重复项），所以不是活跃 bug，但**不要以为去重已经生效**：要加依赖时得先真的实现 `g_install_records`，或自己保证表里不重复。`published` 是安全的（`install()` 会按实际结果写）。

## 依赖、打包与新增注入库

**依赖（prefab AAR）**：`com.bytedance:bytehook:1.1.2` + `com.bytedance.android:shadowhook:2.0.1`（目标名 `bytehook::bytehook` / `shadowhook::shadowhook`），在 `Bcore/box-native/build.gradle` 无条件声明。CMake 里 `find_package` 两者**都要显式写** —— 两个 AAR 的 `prefab.json` 的 `dependencies` 都是空数组，`find_package(bytehook)` 不会带出 shadowhook。**不能** `add_subdirectory` 编源码：两者 CMakeLists 都要求 `cmake_minimum_required(VERSION 4.0.2)`（本项目 3.22.1）且用 `-Weverything -Werror`。

**打包坑（必须保留的 `pickFirsts`）**：这两个 AAR 把同一个 ELF 装了两份 —— `jni/<abi>/lib{bytehook,shadowhook}.so`（strip 过）与 `prefab/modules/<mod>/libs/android.<abi>/*.so`（带 debug_info、未 strip），两者 BuildID 相同。box-native 开了 `prefab = true` 且 `vmpreload` 通过 prefab 目标链接，AGP 的 `copyDebugJniLibsProjectOnly` 会把 prefab 那份复制进 `library_jni`，宿主 app 合并时就与 AAR 自带 `jni/` 撞成：

```
2 files found with path 'lib/arm64-v8a/lib….so'
```

因此 `app/build.gradle` 的 `packagingOptions.jniLibs` 里必须 `pickFirsts.add('**/libbytehook.so')` 与 `pickFirsts.add('**/libshadowhook.so')`（和 `libc++_shared.so` 一样用 `.add()`，AGP 9 的 `pickFirsts` 是只读 Set 无 setter）。**不要**改用 `packaging { excludes }` 删 `jni/` 那份：prefab 副本在 `library_jni` 里、由 CMake 运行时依赖决定是否入包，exclude 掉 AAR 的 `jni/` 在未开 prefab 的变体里会把 so 彻底弄丢。ShadowHook AAR 还额外带一个 `libshadowhook_nothing.so` 空壳（prefab 里没有对应项，不冲突）——**它绝不能删**：libshadowhook 在 `sh_linker_init()` 末尾按名 `dlopen("libshadowhook_nothing.so")`，用这次加载触发 linker 的 `soinfo` 布局扫描；拿不到就整条初始化以 `init-errno 12`（`INIT_LINKER`）失败，PLT 腿（ByteHook 1.1.x 的 dl-init 监视也建在这上面）整体不可用。`libbytehook.so` 的 `DT_NEEDED` 含 `libshadowhook.so`，两个必须落在同一目录，否则访客 `LD_PRELOAD` 解析依赖失败 → `exit 127`。

**新增任何注入库时必须一起改三处**：

1. `hook/self_libraries.h` 的 `kSelfLibraries[]`（so 全名，当前 8 项：vmcore/vmpreload/dobby/lsplant/lzma/bytehook/shadowhook/shadowhook_nothing）；
2. `io/exec_shim.cpp` 的 `kShimLibraries[]`（so 全名，exec 时解包到 `/files/.shim/`，当前含 `libvmpreload.so`/`libdobby.so`/`libbytehook.so`/`libshadowhook.so`/`libshadowhook_nothing.so`/`libc++_shared.so`）；
3. `hide/hide_init.cpp` 的 `kHiddenLibraries[]`（**短名，无 `lib`/`.so`**，当前 8 个：vmcore/vmpreload/lzma/dobby/lsplant/bytehook/shadowhook/shadowhook_nothing），以及 `Bcore` 里 `LinkManager.DEFAULT_HIDDEN_LIBRARIES` 的同一份短名列表。

## 三个后端的模式选择

**MANUAL 而非 AUTOMATIC**：AUTOMATIC 模式下 GOT 里写的是 hub trampoline，每个替换函数必须 `BYTEHOOK_STACK_SCOPE()` + `BYTEHOOK_CALL_PREV` 走它自己的 per-thread 帧栈（**上限 16 帧**），与本项目「从 `HookSlot` 取原始地址转发」的模型不兼容，帧栈满就 abort。MANUAL 下 GOT 直接写 `new_func`，`get_prev_func`/`pop_stack` 会 abort，原始实现只能从 hooked 回调（`status_code == ORIG_ADDR`）拿 —— 本实现改用**调用方 dlsym 的结果**，更可靠（GOT 旧值取决于链接器解析顺序，还可能被别的框架先改过）。

**ShadowHook 固定 MULTI 模式**（`SHADOWHOOK_HOOK_WITH_MULTI_MODE`）：SHARED（默认）要求每个替换函数返回前执行 `SHADOWHOOK_POP_STACK()` / `SHADOWHOOK_STACK_SCOPE()` 清 per-thread 帧栈，而本项目 `hooked_*` 统一通过 `HookSlot` 转发（`io/hook_call.h` 的 `pick_original` / `dispatch`），不会调这些宏 —— 漏调的后果是**替换实现只生效一次**，之后 hub 判定重入直接走真实函数，静默失效。MULTI 不要求清栈且能与进程里其它框架的 shared/multi 代理共存；UNIQUE 不用（同一地址只能 hook 一次、不能共存，宿主进程里太容易 `MODE_CONFLICT`）。`shadowhook_init` 只认第一次，ByteHook 后端与 shadowhook inline 后端共用 `box::hook::shadowhook_prepare()` 的同一个 `call_once`；安装成功后 `orig_addr` 为空说明代理链没建立（转发会打到替换实现自己 → 无限递归），立刻 `shadowhook_unhook(stub)` 回滚。

**island 池上限**：ShadowHook 在 arm64 上只在函数入口写一条 4 字节相对跳转，二级绝对跳转放 island 内存池。池按 ELF 分配，**4KB 页约 256 个 hook 点**、16KB 页约 1024 个；耗尽时安装失败并返回 errno 40/41/42（`HOOK_ISLAND_{EXIT,ENTER,REWRITE}`）。这是库的容量上限，不是配置错误，应降级到 PLT 腿或放弃该点。好处是短函数也能打（不受 Dobby 的 12/16 字节 `has_room_for_patch` 限制）。

**已知行为**：`bytehook_add_ignore` 只有返回 0 才算成功（非 0 都是 IGNORE=25）；传 basename 即可，64 位上 `bh_linker_elf_is_match` 对不含 `/` 的名字用 `ends_with`，同一份库解包到不同目录会被一起忽略。`bh_task_check_pre_hook` 在「callee 名字解析不到导出地址」时会把整个 task 丢掉（一个 GOT 都不改），所以后端在「有候选调用者但 0 修改」时会去掉 callee 限定重试一次。

## 硬约束 / 陷阱（速查）

- 新增 `.cpp` 必须同步改 `Bcore/box-native/src/main/jni/CMakeLists.txt` 的 `BOX_HOOK_SOURCES`，否则链接期 undefined。
- 普通符号**只装 PLT**；只有 `force_inline` 与 PLT 整表兜底才走 inline。改 `hook_config.h` 前先读 `hook/docs.md` §9/§11/§12。
- 后端切换只改 `hook_config.h` 常量重编，**不要**加 Gradle 属性 / CMake 缓存变量。
- 三条腿都不许把「已改写的入口」当原始实现发布（`HookSlot::publish` 只认第一次，先发布入口地址会让 inline 的 trampoline 永远写不进槽 → 自递归）。
- `duplicate` / `conflict` 恒 false，别当契约用。
- `find_package(bytehook)` 与 `find_package(shadowhook)` 都要写；`app/build.gradle` 两条 `pickFirsts.add` 不能删。

## 延伸阅读

- [05-syscall.md](./05-syscall.md) — `force_inline` 的 `mprotect` 使用点、`PatchGuard` 串行化
- [04-hide.md](./04-hide.md) — `phdr_hider` 的两个 `force_inline` 点、`set_extra_disguise_matcher`
- [03-io-redirect.md](./03-io-redirect.md) — `HookSpec` 表、`pick_original` / `dispatch`
- [../../AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md) — §4.2 / §4.2.1 机制、§5.2.1 未实现字段、§8 变更记录（**默认值条目已过时，以 `hook_config.h` 为准**）
