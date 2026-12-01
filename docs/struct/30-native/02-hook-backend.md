# 02 · Hook 机制层（`hook/`）

> 本文讲 `Bcore/box-native/src/main/jni/hook/`：与业务无关的 Hook 基础设施。`io/` / `hide/` / `syscall/` / `crc/` 都只写 `Hook::Spec` 表，不直接碰 Dobby / ByteHook / ShadowHook / LSPlt。属 Native 层的「机制层」，上承 [01-overview.md](./01-overview.md) 的 `Hook::prepare()`，下接各业务模块。

## 职责 / 定位

- 把「符号解析 → 补丁空间检查 → trampoline 发布 → 后端分发」收成一套机制；
- 业务层只提供 `Hook::Spec`（符号名 / 替换实现 / `Hook::Slot` / `force_inline`）；
- 四个第三方后端（Dobby / ByteHook / ShadowHook / LSPlt）**无条件编译链接进 `libvmpreload.so`**，谁真的下 hook 由 `hook/hook.h` 的编译期常量决定。

## 文件 → 职责

整个机制层只有 **两个头 + 六个 `.cpp`**，全部平铺在 `hook/` 下，没有子目录：

| 文件 | 职责 |
|---|---|
| `hook/hook.h` | **公共接口**，`class box::Hook` 的静态成员：后端枚举与编译期常量（`InlineFramework` / `PltFramework` / `kInlineFramework` / `kPltFramework` / `kPltScopeAll`）、`Slot` / `Once` / `Install` / `Spec` / `InlineOutcome`、`class Installer`、`slot_get` / `slot_get2` / `slot_publish` / `slot_available` / `publish_to_slot` / `make_spec`、`prepare()` / `log_config()` / `install()` |
| `hook/backends.h` | 四个后端库的**薄封装声明**（`namespace box` 内的自由函数，不是公共接口，只由 `hook_backend.cpp` 调用）：`dobby_patch_size` / `dobby_has_room` / `dobby_install`、`shadowhook_prepare` / `shadowhook_install`、`bytehook_prepare` / `bytehook_install`、`lsplt_prepare` / `lsplt_install` |
| `hook/hook_backend.cpp` | **后端分发器**：`Hook::install(Install) -> bool` 按 `force_inline` / 常量决定走哪条腿；**PLT 优先、inline 兜底**。含 `g_entries` 入口补丁记录、`Hook::prepare` / `Hook::log_config`、`slot_publish` / `slot_available` / `publish_to_slot` |
| `hook/dobby_backend.cpp` | inline 后端 A：`dobby_patch_size` / `dobby_has_room` / `dobby_install`（补丁空间检查、无 trampoline 回滚） |
| `hook/shadowhook_backend.cpp` | inline 后端 B：`shadowhook_prepare`（`shadowhook_init(MULTI)`，`call_once`）/ `shadowhook_install`（`shadowhook_hook_func_addr_2` + `SHADOWHOOK_HOOK_WITH_MULTI_MODE`；按 errno 分类打日志：island 耗尽 40/41/42、DUP 20/36、MODE_CONFLICT 43） |
| `hook/bytehook_backend.cpp` | PLT/GOT 后端 A：`shadowhook_prepare()` + `bytehook_init(MANUAL)` + `bytehook_hook_partial(all)` 长期任务；靠 ShadowHook 的 dl-init 监视自动覆盖新加载的 so |
| `hook/lsplt_backend.cpp` | PLT/GOT 后端 B：`lsplt::RegisterHook(dev, inode, symbol, replacement, nullptr)` + `CommitHook()`。按 (dev, inode) 定位目标 ELF，**没有 dl-init 监视**，靠 `Syscall::register_library_load_observer()` 在每次 so 加载后重提交；`callee` 与 `backup` 都忽略 |
| `hook/libc_hook.cpp` | `Hook::Installer` 的实现：`dlopen("libc.so")` + `dlsym`、函数过短放弃、无 trampoline 回滚。纯 inline 配置下**同地址去重**（arm64 上 `stat64`/`creat64`/`scandir64` 常与基础符号同地址，重复补丁会失败）；有 PLT 腿时原样放行（别名对应不同 GOT 槽，必须逐个装） |
| `hook/README.md` | 机制层定位一句话（设计细节在本文） |

> 「自身库名单」不再有独立的 `hook/self_libraries.h`：判定统一走 `box::Config::is_self_library()`（`config/config.h`），被 `syscall/syscall_scan.cpp` 的注入库判定、`hide/phdr_hider.cpp` 的 `needs_disguise()`、PLT 腿的 `bytehook_add_ignore` 共用。

## 两个独立槽位、四个后端

**没有构建参数**。Dobby / ByteHook / ShadowHook / LSPlt 四个库无条件编译并链接进 `libvmpreload.so`；谁真的下 hook 由 `hook/hook.h` 的常量决定（`static constexpr`，`class Hook` 的成员）：

```cpp
// hook/hook.h
class Hook {
public:
    enum class InlineFramework { kNone, kDobby, kShadowhook };  // 单选
    enum class PltFramework    { kNone, kBytehook, kLsplt };    // 单选

    static constexpr InlineFramework kInlineFramework = InlineFramework::kDobby;
    static constexpr PltFramework    kPltFramework    = PltFramework::kBytehook;
    static constexpr bool            kPltScopeAll     = true;
    ...
};
```

**策略是编译期常量，运行期没有开关**：头注释写死理由 —— 同一进程只有一套后端库，运行期切换必然出现「一半 hook 走 Dobby、一半走 ShadowHook」的撕裂状态。

> **⚠️ 与 AGENTS_MEMORY.md 的偏差（以源码为准）**：AGENTS_MEMORY.md §4.2.1 / §8 记录的默认值是
> `kNone + kBytehook`（并称 `6f692e0`/0.8.10 「改回 kNone」、`9afba2c`/0.8.8 的 kDobby 「已回滚」），
> **该知识库条目已过时**。当前源码为 `kInlineFramework = kDobby` + `kPltFramework = kBytehook`
> （`hook/hook.h`，两个常量都在 `class Hook` 里），即**两腿都开**。但「两腿都开」≠「每个符号都跑 inline」
> —— 有效行为见下一节：**PLT 优先、inline 兜底**，普通路线仍然不跑 inline。

**为什么 inline 是单选枚举而不是两个 bool**：Dobby 与 ShadowHook 做的事完全重叠 —— 都改写同一个函数入口的头几个字节跳进替换实现，两条同时开只会互相覆盖对方的补丁（后装的那个看到入口已是跳转指令，要么失败要么把前者的 trampoline 写坏）。因此是「inline 槽位选一个实现」，**不是**「两个独立开关」。

`Hook` 把它们包装成 constexpr 查询函数 `uses_inline_hook()` / `uses_plt_hook()` / `inline_backend_name()` / `plt_backend_name()`，业务层只读这几个函数。（`uses_both_legs()` / `plt_scope_all()` / `force_inline_framework()` / `force_inline_backend_name()` 已删除：inline 腿是必配项，不再有「纯 PLT 配置下退回 Dobby」这条路径。）

| 配置 | 行为 |
|---|---|
| `kInlineFramework=kNone`（任何 PLT 取值） | 配置错误：`Hook::log_config()` 打一条 LOGE，`install()` 一律返回未安装 |
| `kInlineFramework=kDobby`，PLT=`kNone` | 老的 dobby 行为：进程级全拦截，改系统库代码页 |
| `kInlineFramework=kShadowhook`，PLT=`kNone` | 同上换 ShadowHook：arm64 入口只写 4 字节，短函数也能打（`dobby_has_room` 的 12/16 字节限制消失），但受 island 池上限约束 |
| **`kDobby` + `kBytehook`（当前默认）** | **PLT 优先、inline 兜底**：普通符号只装 PLT；inline 只用于 `force_inline` 点与「PLT 腿不可用」时的整表回退。见下节 |

### 安装决策流程

`hook/hook_backend.cpp` 的 `Hook::install(const Install &request)`，三层扁平判定，无嵌套：

```
Hook::install(Install req)
  ├─ replacement/symbol/target 为空           → LOGE，返回未安装
  ├─ uses_inline_hook() == false（kNone）     → 返回未安装（配置错误，log_config 已报）
  ├─ req.force_inline                         → install_inline_leg()，返回
  ├─ uses_plt_hook() && install_plt_leg() 成功 → 返回已安装
  └─ 其余（PLT 未配 / 未起来）                 → install_inline_leg()，返回
```

- `install_plt_leg()` 按 `kPltFramework` 分派到 `bytehook_install` 或 `lsplt_install`，两者都以「登记成功」为 `installed` 为真；LSPlt 的 `CommitHook()` 是全局的，某次提交失败只打 `LOGW`，下一次 so 加载会重试。
- `install_inline_leg()` = `patch_inline_once()`（`kOurs` → `kAlreadyHooked`；`kForeign` → `kHookedByOther`；否则 `PatchGuard` + `patch_inline_entry()`），只有 `kInstalled` / `kAlreadyHooked` 算成功 —— `kHookedByOther` 时替换实现根本不会执行，报成功会把调用方的保底路径挡掉。
- `install()` 直接返回 `bool`：真 = 该入口已被拦住，不代表原始实现一定已交付（`Hook::Slot` 可能仍为空，替换实现退回裸 syscall）。
- 入口可能已被改写（`target_may_be_rewritten()` = 补丁记录命中 或 记录不完整）时，PLT 腿把 `publish` 置空 —— 绝不把已跳向替换实现的入口当原始实现发布。
- 两条腿不会在同一次安装里都落地。

`hook/hook.h` 头注释的原文语义（务必连同读）：

- **两腿都配（当前默认）时 inline 只用于两种情况**：① 单次安装带 `force_inline` —— 该点必须进程级生效，只走 inline；② PLT 腿不可用（init 失败 / 模式冲突 / 任务登记失败）—— 整张表退回 inline，避免「PLT 没起来 → 全部 hook 静默失效」。
- **不全量叠加**的原因：`io/io_install.cpp` 一张表 ~100 个符号，全量 inline 会改写大量 libc 代码页并耗尽 ShadowHook 的 island 池（每 ELF 约 256 点）。
- **取舍 / 代价**：PLT 盖不到「库内直接调用 / dlsym 得到的函数指针」，这类点必须自己标 `force_inline`。
- **发布约束**：**PLT 不得把已被改写的入口当原始实现发布**（否则替换实现转发即跳回自己，无限递归）。两条腿不会在同一次安装里都生效，此约束由 `install_plt_leg()` 里的 `target_may_be_rewritten()` 判定保证。

**inline 是必配项**：`InlineFramework::kNone` 只作为「`hook/hook.h` 被改错」的哨兵 —— `Hook::log_config()` 打一条 LOGE，`install()` 直接返回未安装。

**`force_inline` 当前使用点**（PLT 腿覆盖不到，全仓库只剩这三处）：

| 位置 | 符号 / callee | 为什么 |
|---|---|---|
| `syscall/mprotect.cpp:141` | `mprotect` | 授可执行权限的调用可能来自任何 ELF |
| `hide/phdr_hider.cpp:164` | `dl_iterate_phdr` | 模块枚举过滤必须进程级生效 |
| `hide/phdr_hider.cpp:196` | `__loader_dl_iterate_phdr`，`callee = "ld-android.so"` | 符号在 linker 里不在 libc 里，PLT 腿按 callee 解析不到 |

> `syscall/mprotect.cpp` 那条走的是 `Hook::Install` 结构体字面量（`Hook::install(request)`），`hide/phdr_hider.cpp` 两条前一条走 `Installer::hook(..., /*force_inline=*/true)`、后一条同样走 `Hook::Install` 字面量。

⚠️ `io/io_install.cpp` 里现在**一条 `force_inline` 都没有**：`kPathHooks[]` 的 100 条 `Hook::make_spec(...)` 全部用默认参数（`force_inline = false`），`getdents64` 与 `execve` 也不例外。后果：`readdir` → `getdents64` 与 `system`/`popen` → `execve` 的 libc 内部直接调用**不再被自动覆盖**，只有访客 so 走 GOT 的调用会被拦。

### 不做构建参数的理由

四个库（Dobby / ByteHook / ShadowHook / LSPlt）都无条件编译链接，`hook/hook.h` 只决定哪条腿真的下 hook；`exec/exec_shim.cpp` 的解包清单同样不做构建参数化（清单来自宿主下发的 `box::Config` shim 表）。参数化后 Gradle 属性与 CMake 缓存一旦不同步，就会出现「链接了却没解包」或「解包了却没链接」——这类失败只在访客进程里炸（`exit 127`），排查成本远高于收益。四个库都是 prefab AAR，打包成本一次性付出，关掉某条腿只省几十毫秒初始化。

## 关键数据结构

```cpp
// hook/hook.h（class Hook 的嵌套类型）
struct Slot {                  // 被 hook 函数的原始实现
    std::atomic<void *> fn{nullptr};
};

struct Once {                  // 一次性安装闸门
    static constexpr int kIdle = 0, kInstalling = 1, kDone = 2;
    bool begin() noexcept;     // CAS kIdle → kInstalling
    void finish() noexcept;    // store kDone
    std::atomic<int> state{kIdle};
};

struct Install {               // 一次安装请求，7 个字段
    const char *symbol = nullptr;    // PLT 腿靠它在调用者 ELF 里定位 GOT 槽
    const char *callee = "libc.so";  // 限定 GOT 槽指向哪个库；nullptr 不限定
    void *target = nullptr;          // 已 dlsym 出来的地址
    dobby_dummy_func_t replacement = nullptr;
    void (*publish)(dobby_dummy_func_t original, void *context) = nullptr;
    void *context = nullptr;
    bool force_inline = false;
};

enum class InlineOutcome { kFailed, kInstalled, kAlreadyHooked, kHookedByOther };
```

- **`Slot` 是 `void *` 而不是模板**：`template <typename Fn> class HookSlot` 已删除。槽不需要知道签名，取用方按自己的 typedef 转回去（`io/io.h` 的 ~60 个 `*Func` typedef 就是干这个的），整个仓库因此只需**一份**槽实现。配套的存取是一组 `class Hook` 静态函数：`slot_get(const Slot&)` / `slot_get2(const Slot &first, const Slot &second)`（别名双槽取第一个已发布的）/ `slot_publish(Slot&, void*)` / `slot_available(const Slot&)` / `publish_to_slot(dobby_dummy_func_t original, void *context)`（所有槽共用的发布回调，`context` 即 `Slot *`）。
- **`Hook::Slot` 只认第一次写入**：`slot_publish` 用 CAS（PLT 后端按 ELF 重复回调），先发布入口地址会让 inline 的 trampoline 永远写不进槽 → 自递归。未发布时 `slot_get` 返回 `nullptr`，调用方走裸 syscall。
- **`Once` 区别于 `std::call_once`**：允许「正在安装」与「已完成」区分，安装期重入（Dobby 内部会调 `dlsym`/`sysconf`）不会死锁。
- **`Install::inline_already_installed` 已删除**：它只能表达「这是别名」，表达不了「上次真的补成功」，据此跳过会让失败过的补丁永不重试。现在 `patch_inline_once()` 只在 `lookup_entry()` 命中 `kOurs` 时直接归 `kAlreadyHooked`，否则一律真的下一遍补丁。
- **`InlineOutcome`：把「装没装上」和「入口是不是原始字节」分开**。`kFailed`（入口仍是原始字节）/ `kInstalled`（本次补上，已发布原始实现）/ `kAlreadyHooked`（本项目的补丁早已落到该入口）/ `kHookedByOther`（入口已是改写状态但不是我们改的）。**不要把它退回成 `bool`**：旧接口把「库报错」和「同一入口已装过、这次没拿到转发目标」混成同一个 `false`，`install()` 于是认为入口未改写，转头让 PLT 腿 `publish(dlsym 入口)` —— 替换实现转发即跳回自己，无限递归（`0.8.10` 冷启动 SIGSEGV 的实测成因，512 帧全在 `hooked_pread`）。各后端归约：ShadowHook 的 `HOOK_DUP`/`DUP`/`HOOK_MULTI_DUP`/`MODE_CONFLICT` 与「`orig_addr == target`」→ `kHookedByOther`；Dobby 的 `original == request.target` → `DobbyDestroy` + `kHookedByOther`；`bytehook_install()` 兜底拒绝 `target == replacement` 的发布。
- **`g_entries`：入口状态由分发器自己记**（`hook/hook_backend.cpp` 匿名命名空间）。**定长开地址哈希**：`kEntryCapacity = 1024`（2 的幂）、`kEntryProbeLimit = 64`、`std::atomic<uintptr_t> g_entries[1024]`（0 = 空槽，从不删除），哈希 `value = (uintptr_t)target >> 2; value ^= value >> 17; value *= 0x9e3779b97f4a7c15ULL; index = (value >> 40) & 1023`。入口至少 4 字节对齐，低 2 位存 `EntryMark`：`kOurs`（我们的补丁）/ `kForeign`（入口已不是原始字节，但不是我们改的）。`lookup_entry()` 线性探测遇空槽即判不存在；`record_entry()` 用 CAS 抢槽、`kOurs` 不被 `kForeign` 覆盖。`patch_inline_once()` 据此直接返回 `kAlreadyHooked` / `kHookedByOther`，不再重写别人的 trampoline。**为什么是哈希（0.8.10 事故）**：旧配置 `kShadowhook + kBytehook` 下 io 一张表 ~100 个符号，64 槽必然溢出；「记不住」的真实后果不是「重复补一次」，而是 PLT 腿发布入口地址 → `hooked_pread` 从 `g_pread` 拿到自己 → 512 帧后 sp 撞 guard page（`SEGV_ACCERR`）。现在探测链用尽时 `g_entry_record_complete.store(false)`（单调不可逆），此后 `target_may_be_rewritten()` 一律返回 true（不发布原始实现，转发退回裸 syscall）。**不要再加回「记满就静默 return」**。

## 依赖、打包与新增注入库

**依赖（prefab AAR）**：`com.bytedance:bytehook:1.1.2` + `com.bytedance.android:shadowhook:2.0.1` + `org.lsposed.lsplt:lsplt:2.1`（目标名 `bytehook::bytehook` / `shadowhook::shadowhook` / `lsplt::lsplt`），在 `Bcore/box-native/build.gradle` 无条件声明。CMake 里三个 `find_package` **都要显式写** —— 三个 AAR 的 `prefab.json` 的 `dependencies` 都是空数组，`find_package(bytehook)` 不会带出 shadowhook。**不能** `add_subdirectory` 编源码：bytehook/shadowhook 的 CMakeLists 要求 `cmake_minimum_required(VERSION 4.0.2)`（本项目 3.22.1）且用 `-Weverything -Werror`，LSPlt 的 CMakeLists 在 `LSPLT_STANDALONE=ON` 时要 `find_package(cxx)`（本项目已 exclude `dev.rikka.ndk.thirdparty:cxx`）。

**打包坑（必须保留的 `pickFirsts`）**：这两个 AAR 把同一个 ELF 装了两份 —— `jni/<abi>/lib{bytehook,shadowhook}.so`（strip 过）与 `prefab/modules/<mod>/libs/android.<abi>/*.so`（带 debug_info、未 strip），两者 BuildID 相同。box-native 开了 `prefab = true` 且 `vmpreload` 通过 prefab 目标链接，AGP 的 `copyDebugJniLibsProjectOnly` 会把 prefab 那份复制进 `library_jni`，宿主 app 合并时就与 AAR 自带 `jni/` 撞成：

```
2 files found with path 'lib/arm64-v8a/lib….so'
```

因此 `app/build.gradle` 的 `packagingOptions.jniLibs` 里必须 `pickFirsts.add('**/libbytehook.so')` 与 `pickFirsts.add('**/libshadowhook.so')`（和 `libc++_shared.so` 一样用 `.add()`，AGP 9 的 `pickFirsts` 是只读 Set 无 setter）。**不要**改用 `packaging { excludes }` 删 `jni/` 那份：prefab 副本在 `library_jni` 里、由 CMake 运行时依赖决定是否入包，exclude 掉 AAR 的 `jni/` 在未开 prefab 的变体里会把 so 彻底弄丢。ShadowHook AAR 还额外带一个 `libshadowhook_nothing.so` 空壳（prefab 里没有对应项，不冲突）——**它绝不能删**：libshadowhook 在 `sh_linker_init()` 末尾按名 `dlopen("libshadowhook_nothing.so")`，用这次加载触发 linker 的 `soinfo` 布局扫描；拿不到就整条初始化以 `init-errno 12`（`INIT_LINKER`）失败，PLT 腿（ByteHook 1.1.x 的 dl-init 监视也建在这上面）整体不可用。**也绝不能在 `shadowhook_init()` 之前自己把它 dlopen 进来**（0.9.2 试过，0.9.6 已删）：扫描里认 `load_bias` 的分支要求 `soinfo::constructors_called == 0`，提前加载会让 `call_constructors()` 直接 return，扫描拿不到样本，`check offsets FAILED` 后同样 errno 12 —— 预加载反而会把宿主进程一起弄坏。这个库必须由 `sh_linker_init()` 自己首次加载。`libbytehook.so` 的 `DT_NEEDED` 含 `libshadowhook.so`，两个必须落在同一目录，否则访客 `LD_PRELOAD` 解析依赖失败 → `exit 127`。

**新增任何注入库时只需改一处**：`Bcore/src/main/java/xin/micro/blackbox/server/link/LinkEncapsulation.java` 里的
`HIDDEN_LIBRARIES` / `SELF_LIBRARIES` / `SHIM_LIBRARIES` / `OWNED_DIRECTORIES`
—— 注册时随回包下发，native 侧落在 `box::Config`（`config/config.h`）的
不可变快照里（编译期兜底表 `kBootstrap*` 只在 service 还没连上时生效，不必同步维护）。

## 各后端的模式选择

**MANUAL 而非 AUTOMATIC**：AUTOMATIC 模式下 GOT 里写的是 hub trampoline，每个替换函数必须 `BYTEHOOK_STACK_SCOPE()` + `BYTEHOOK_CALL_PREV` 走它自己的 per-thread 帧栈（**上限 16 帧**），与本项目「从 `Hook::Slot` 取原始地址转发」的模型不兼容，帧栈满就 abort。MANUAL 下 GOT 直接写 `new_func`，`get_prev_func`/`pop_stack` 会 abort，原始实现只能从 hooked 回调（`status_code == ORIG_ADDR`）拿 —— 本实现改用**调用方 dlsym 的结果**，更可靠（GOT 旧值取决于链接器解析顺序，还可能被别的框架先改过）。

**ShadowHook 固定 MULTI 模式**（`SHADOWHOOK_HOOK_WITH_MULTI_MODE`）：SHARED（默认）要求每个替换函数返回前执行 `SHADOWHOOK_POP_STACK()` / `SHADOWHOOK_STACK_SCOPE()` 清 per-thread 帧栈，而本项目 `hooked_*` 统一通过 `Hook::slot_get(&g_xxx)` 取原始地址、自己 `if (original != nullptr) return original(...)`、否则退回裸 syscall（`hook_call.h` 的 `pick_original` / `dispatch` 已删除），不会调这些宏 —— 漏调的后果是**替换实现只生效一次**，之后 hub 判定重入直接走真实函数，静默失效。MULTI 不要求清栈且能与进程里其它框架的 shared/multi 代理共存；UNIQUE 不用（同一地址只能 hook 一次、不能共存，宿主进程里太容易 `MODE_CONFLICT`）。`shadowhook_init` 只认第一次，ByteHook 后端与 shadowhook inline 后端共用 `shadowhook_prepare()` 的同一个 `call_once`；安装成功后 `orig_addr` 为空说明代理链没建立（转发会打到替换实现自己 → 无限递归），立刻 `shadowhook_unhook(stub)` 回滚。

**island 池上限**：ShadowHook 在 arm64 上只在函数入口写一条 4 字节相对跳转，二级绝对跳转放 island 内存池。池按 ELF 分配，**4KB 页约 256 个 hook 点**、16KB 页约 1024 个；耗尽时安装失败并返回 errno 40/41/42（`HOOK_ISLAND_{EXIT,ENTER,REWRITE}`）。这是库的容量上限，不是配置错误，应降级到 PLT 腿或放弃该点。好处是短函数也能打（不受 Dobby 的 12/16 字节 `dobby_has_room` 限制）。

**LSPlt 与 ByteHook 的取舍**（同为 PLT/GOT 后端，模型不同）：

- **定位方式**：ByteHook 按 `callee` 名（或 all）在运行期枚举 ELF 打 GOT；LSPlt 只按 **(dev, inode)** 定位，调用方必须先自己 `MapInfo::Scan()` 找到目标 ELF。因此 `hook/lsplt_backend.cpp` 自己维护一张 `KnownElf` 表（`dev`/`inode`/`start` + 每个 hook 的两个位：`registered` 已提交成功、`pending` 已入队未确认；`CommitHook()` 的队列是一次性的，失败时必须丢掉 `pending` 重登记，否则那几条组合会被永久漏掉），`Install::callee` 对 LSPlt **完全无效**。
- **两段式提交**：`RegisterHook()` 只入表，`CommitHook()` 才真改 GOT，且 `*backup` 只有提交后才有值。本项目不取 backup（原始实现一律来自调用方 dlsym 的结果），所以恒传 `nullptr`，也就不用 `InvalidateBackup()`。
- **没有 dl-init/dl-fini 监视**：ByteHook 借 ShadowHook 的 `soinfo::call_constructors` invisible hook 在新 so 加载时自动补；LSPlt 完全没有这条路径。本后端因此在 `prepare()` 里注册 `Syscall::register_library_load_observer()`，每次 dlopen 返回点重新扫描 + 提交（`lsplt_install()` 会先提交一次，观察者只负责后续新加载的 so）。
- **备份语义**：LSPlt 打补丁前会把整个映射段用 `mmap` + `mremap(MREMAP_DONTUNMAP)` 搬成匿名副本，再 `MAP_FIXED` 拷回原内容——即**被 hook 的 so 的代码页不再是文件页**。这对 `/proc/self/maps` 视图与 `dl_iterate_phdr` 都有影响（`hide` 模块按 path 过滤时仍能拿到原 path，不受影响）。
- **代价**：每次新 so 加载都会在 dlopen 返回点线程上做一次全量 `MapInfo::Scan()` + 一次 `CommitHook()`，是毫秒级同步开销；ByteHook 的自动补丁同样在这个线程，量级相近。

**已知行为**：`bytehook_add_ignore` 只有返回 0 才算成功（非 0 都是 IGNORE=25）；传 basename 即可，64 位上 `bh_linker_elf_is_match` 对不含 `/` 的名字用 `ends_with`，同一份库解包到不同目录会被一起忽略。`bh_task_check_pre_hook` 在「callee 名字解析不到导出地址」时会把整个 task 丢掉（一个 GOT 都不改），所以后端在「有候选调用者但 0 修改」时会去掉 callee 限定重试一次。

## 硬约束 / 陷阱（速查）

- 新增 `.cpp` 必须同步改 `Bcore/box-native/src/main/jni/CMakeLists.txt` 的 `BOX_HOOK_SOURCES`，否则链接期 undefined。
- 普通符号**只装 PLT**；只有 `force_inline` 与 PLT 整表兜底才走 inline。inline 槽位必须配置（`kNone` = 配置错误，什么都不装）。改 `hook/hook.h` 前先读本文「两个独立槽位、四个后端」与「`InlineOutcome`」两节。
- 后端切换只改 `hook/hook.h` 的 `kInlineFramework` / `kPltFramework` 常量重编，**不要**加 Gradle 属性 / CMake 缓存变量 / 运行期开关。
- 三条腿都不许把「已改写的入口」当原始实现发布（`Hook::slot_publish` 只认第一次，先发布入口地址会让 inline 的 trampoline 永远写不进槽 → 自递归）。
- `Hook::Slot` 是 `std::atomic<void *>`，取用方自己 `reinterpret_cast` 回函数指针 typedef 并做 null 检查；**不要**再引入按签名特化的模板槽。
- `find_package(bytehook)` / `find_package(shadowhook)` / `find_package(lsplt)` 三个都要写；`app/build.gradle` 两条 `pickFirsts.add` 不能删（LSPlt 的 AAR 只带 prefab、没有 `jni/`，不需要第三条）。

## 延伸阅读

- [05-syscall.md](./05-syscall.md) — `force_inline` 的 `mprotect` 使用点、`PatchGuard` 串行化
- [04-hide.md](./04-hide.md) — `phdr_hider` 的两个 `force_inline` 点、`set_extra_disguise_matcher`
- [03-io-redirect.md](./03-io-redirect.md) — `Hook::Spec` 表、`slot_get` / `slot_get2` 与裸 syscall 兜底
- [../../AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md) — §4.2 / §4.2.1 机制、§8 变更记录（**默认值条目已过时，以 `hook/hook.h` 为准**）
