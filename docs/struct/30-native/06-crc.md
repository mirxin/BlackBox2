# 06 · CRC 对抗（`crc/`）

> 本文讲 `Bcore/box-native/src/main/jni/crc/`：对抗 **libc / ART 完整性校验**（检测方从 maps 找模块基址 → 读内存算 CRC → 与磁盘文件逐字节比对）。这是 Native 层机制最密、最容易「越伪装越露馅」的模块。

> **⚠️ 当前状态：子系统完整，但默认未激活。** `Bcore/box-native/src/main/jni/preload.cpp` 的
> `register_builtin_modules()`（`:41`）只注册 `link` / `hide` / `io` / `syscall` 四个模块，
> **`crc` 连注释行都没有**（不是「注释掉的注册」，是彻底不存在）。
> 所以 `crc` 虽被完整编进 `libvmpreload.so`（`BOX_CRC_SOURCES` 的 7 个 `.cpp` 一个没少，
> `Crc::preload_init()` 也实现好了），**默认不注册 / 不初始化 / 不激活**。
> `AGENTS_MEMORY.md §4.6` 记「当前已注册 / 已重新启用」，该知识库条目已过时；
> §4.1 / §4.8 / §5.2 记「crc 是关的」才与源码一致。
> **若需启用**：在 `register_builtin_modules()` 里加一行
> `Preload::register_module("crc", &Crc::preload_init, 400);`（400 是最合适的优先级：它依赖
> hide 的 `read` hook 与 io/syscall 的既有 hook 布局）；**启用前请以源码核对 §4.6 的机制描述**。
> 下文的 4 通道 / 8 观察者 / 三缓冲等描述是**代码里真实存在的机制**，不因默认停用而失效 —— 一旦启用即按此运行。
> 启用入口 `crc_init.cpp` 的 `Crc::preload_init()`（`:17`）。历史上的 `BOX_CRC_DISABLE=1` 二次门控已随精简 env 依赖移除。

## 职责 / 定位

检测方套路：

```
/proc/self/maps → 模块基址 → 读内存算 CRC
                          → (或 raw svc 读磁盘文件) 与磁盘逐字节比
```

框架因为 Dobby/PLT hook 改写过可执行段，**活内存 ≠ 磁盘文件**，直接比对必露馅。本模块的目标是让「磁盘侧读到的字节」与「内存侧读到的字节」自洽。

### 0.8.9 起「磁盘侧为主」，不再双向对等

设可执行内存真实字节 `P`（被 Dobby 打过补丁）、磁盘原文件 `D`：

| 策略 | 磁盘读 | 内存读 | 结果 |
|---|---|---|---|
| 旧「双向对等」 | `P`（镜像填活内存） | `D`（`sanitize_memory` 换成磁盘） | 检测方各读一次立刻得 `D ≠ P`：**比不伪装还糟** |
| 只伪装内存侧 | `D` | `D` | **挡不住**：检测方直接解引用 `region.start` 算 CRC，没有 syscall 可拦 |
| **0.8.9：磁盘侧为主** | `P`（镜像 = 当前活内存） | `P`（原样，不改写） | **唯一自洽**：两边都是 `P` |
| 容器建不起来（兜底） | `D` | `D`（改写内存读数为磁盘） | 退回到「两边都是 `D`」 |

**判据 `Crc::image_container_active(module_index)`（声明 `crc/crc.h:173`，实现 `crc_snapshot.cpp:721`）**：`Crc::sanitize_memory`（`crc_image.cpp:945`）与 `Crc::touches_image`（`:916`）共用它；**新代码判断「要不要伪装内存」必须走它**，不要另立标志。容器就绪 → 内存侧一律 `continue` 跳过（`crc_image.cpp:970` 那段带长注释的 `continue`）。

## 四通道（检出力强 → 弱）

| # | 通道 | 文件 | 做什么 |
|---|---|---|---|
| ① | **磁盘 → 内存** | `crc_snapshot.cpp` + `crc_filehook.cpp` | 生成「内容 = 当前活内存」的镜像文件：大小 / ELF 头 / 程序头 / 节表不变，用活内存覆盖所有 `PT_LOAD`（含可写段，按 `p_filesz` 截断），把对目标模块的**只读打开**重定向过去 |
| ② | **fd / 路径身份** | `crc_viewhook.cpp` + `io/view_filter.cpp` | 4 个视图修正：`fstat`/`fstatat(AT_EMPTY_PATH)`/`statx` 归还真实模块 stat、`readlink` 归还真实模块路径、`stat(镜像路径)` 同上、`getdents64` 藏 `.artwork` 与 `.art_cache_*` |
| ③ | **raw svc 层** | `crc_svcbridge.cpp` | 应用 so 的 svc 站点 + 匿名跳板页改写 + gate 里换路径 / 伪造身份（见下） |
| ④ | **内存 → 磁盘** | `crc_image.cpp` + `crc_memread.cpp` | **仅兜底**：容器建不起来时把 `read(/proc/<pid>/mem)` / `pread*` / `process_vm_readv` / `ptrace` 读数换成磁盘字节 |

**两级判定**（省 syscall）：先比 `size == file_size + Crc::kImageSlackBytes`（一次整数比较，不发 syscall），命中才裸 `readlinkat` 确认。

### 刻意不做（对照 `crc/README.md`）

- **不**映射影子 libc；
- **不**改 `link_map` / `DT_DEBUG` / `r_debug`；
- **不**改 maps 视图（那是 [04-hide.md](./04-hide.md) 的职责）；
- **不**伪造 `libc.so` 文件本身。

## 文件 → 职责

`crc/` 现在是 **1 个头 + 7 个 `.cpp`**（旧版 7 个 `crc_*.h` 已在本次重构中合并成单个 `crc/crc.h`，269 行，`class box::Crc`）：

| 文件 | 职责 |
|---|---|
| `crc/crc.h` | **唯一的公共头**，`class box::Crc`：容量常量（`kMaxImageModules=64`、`kMaxImageRanges=768`、`kImageSlackBytes=4096`）、`ImageRange` / `ImageModule` 结构体、`class ImageReader`、以及全部静态 API（`prepare_images` / `add_image_module` / `image_generation` / `image_range_count` / `image_module_at` / `copy_image_module*` / `copy_image_ranges` / `read_image_bytes` / `find_image_module*` / `touches_image` / `sanitize_memory` / `image_container_active` / `ensure_image_container` / `find_redirect_module` / `install_file_hooks` / `install_svc_bridge` / `install_view_filters` / `install_memory_hooks` / `preload_init`） |
| `crc/crc_init.cpp` | `Crc::preload_init()` 四步初始化顺序、`Hook::Once` 幂等（`g_once`） |
| `crc/crc_image.cpp` | `ImageTable` 三缓冲 + 读者护栏、`prepare_images()`（`:526`）、`add_image_module()`、`publish_table()`、`copy_image_module*()` / `copy_image_ranges()` / `image_generation()`、`touches_image()`（`:916`）/ `sanitize_memory()`（`:945`）；目标模块固定为默认 `libc.so,libart.so`（旧 `BOX_CRC_MODULES` 解析已移除） |
| `crc/crc_snapshot.cpp` | 镜像容器：`fill_image_locked()`（`:168`）、`kMinRefreshIntervalNs`（`:49`）、`image_container_active()`（`:721`）、`ensure_image_container()`（`:731`）、承载目录探测（`.artwork` 在 `:430`）、镜像文件名（`:73`） |
| `crc/crc_filehook.cpp` | `Crc::install_file_hooks()`（`:204`）/ `match_module()` / `Crc::find_redirect_module()`（`:200`）：`openat` 等只读打开重定向（默认开启，旧 `BOX_CRC_FILE_REDIRECT=0` 门控已移除） |
| `crc/crc_viewhook.cpp` | 4 个 fd / 路径视图过滤器的**唯一注册者**（`Crc::install_view_filters()` `:218`，四个 `Io::set_*_filter` 在 `:227-230`） |
| `crc/crc_svcbridge.cpp` | 匿名 svc 跳板桥、`stub_watchdog_main()`（`:580`）、`sweep_anonymous_stubs()`（`:269`）、`instrument_probe_modules()`（`:534`）、`on_probe_svc_site()`（`:324`）、`on_library_loaded()`（`:477`）、`Crc::install_svc_bridge()`（`:938`） |
| `crc/crc_memread.cpp` | `Crc::install_memory_hooks()`（`:397`）/ `every_module_has_container()`（`:65`）/ `sanitize_memory` 的各个读取挂点（兜底通道） |
| `crc/README.md` | 「刻意不做」清单与设计取舍 |

## 初始化顺序（`crc_init.cpp` 的 `Crc::preload_init()`，`:17`）

```
prepare_images()       ① 建 PT_LOAD→文件偏移 索引（装 hook 之前，避免经过自己）
        │  0 区间 → LOGW("crc: no PT_LOAD ranges indexed, memory sanitizing stays disabled") 并 return
        ▼
prepare_image_files()  ② 先只建容器、不填内容（顺序关键：判据要先就绪）
        ▼
install_memory_hooks() ③ 只在「还有模块没容器」时装；全就绪直接返回
        │                 （否则在 libc 可执行段留下 read/pread 入口补丁，
        │                  正是检测方逐段 CRC 能抓到的东西）
        ▼
install_file_hooks()   ④ 磁盘侧重定向（命中时按当时内存生成，天然含前面所有补丁）
        ▼
LOGI("crc: init done (memory hooks=%s, file redirect=%s)")
```

`crc_memread.cpp:414` 的 `if (every_module_has_container())` 为 true 时 `Crc::install_memory_hooks()`（`:397`）**整个跳过** —— 容器就绪后那套 libc inline hook 零影响却留补丁，得不偿失。

## 关键约束与机制

### 目标、文件、节流

| 项 | 值 / 位置 |
|---|---|
| 默认目标模块 | `libc.so,libart.so`（`crc_image.cpp` 里的过滤器，旧 `BOX_CRC_MODULES` 解析已移除） |
| **不保留常开 fd** | 检测方枚举 `/proc/self/fd`，只要有一个「大小等于 libc 且 ELF 头开头」的 fd 就判活内存镜像。磁盘字节每次 `open → pread64 → close`；批量搬运用 `Crc::ImageReader`（`crc/crc.h:65`）一次 open 多次 pread、析构 close |
| 镜像文件名 | `<cache>/.artwork/.art_cache_<pid>_<idx>.bin`（`crc_snapshot.cpp:73` 的 `snprintf`、`:430` 的 `"%s/.artwork"`）—— 子目录规避「只扫一层」的目录检测；memfd 名 `art-cache`；**解析命名不要用 `sscanf`** |
| 重建节流 | `kMinRefreshIntervalNs = 250ms`（`crc_snapshot.cpp:49`）+ `SnapshotSlot::last_refresh_ns` 原子快路径（`SnapshotSlot` 在 `:76`，字段 `:83`；`refresh_not_due()` 在 `:98`） |
| 搬运 | `fill_image_locked` 优先 `copy_file_range`（`__NR_copy_file_range` 有 `#ifndef` 兜底），失败退 `pread`+`pwrite`；`PT_LOAD` 写计划按 `kMaxImageRanges` 建一次缓存 |
| 承载目录 | 按可写性逐个尝试 `$TMPDIR` / `$TMP` / `$TEMP` / `$HOME` / `EXTERNAL_STORAGE`；preload 早期从 `/proc/self/maps` 反推 `/data/data/<pkg>/{cache,files,code_cache}` |

### 0.8.9 结构：`ImageTable` 三缓冲

`crc_image.cpp:59` 起：`struct ImageTable`（`ranges[kMaxImageRanges]` + `modules[kMaxImageModules]`）、`kTableCount = 3`（`:66`）、`g_tables[3]`（`:68`）、`g_active_table`（`:69`）、`g_reader_count[3]`（`:71`）、`g_generation`（`:73`）、`struct TableRead` 护栏（自增计数 → 复查活动下标与 `g_generation` 都没变才用，`:99-107`）。

- **为什么三块而不是双缓冲**：读者持护栏时要跑 `pread64` 几十毫秒，双缓冲的写者等不到空槽只能阻塞或覆盖；三块让写者总有一块非活动表可写。表在 `.bss`，不动态分配（检测方会扫堆上的异常对象）。
- **`Crc::image_module_at()` / `Crc::image_ranges()` 返回活动表内部指针，只在当前调用栈有效**；要长期/跨线程持有必须 `copy_image_module()` / `copy_image_module_path()` / `copy_image_ranges()`；长期缓存靠 `image_generation()` 比对。
- **`Crc::add_image_module()` 由 `crc_svcbridge.cpp` 在插桩应用 so 后调用**（`crc_svcbridge.cpp:445` 附近注释）：在 `instrument_probe_modules()` 里登记后、`scan_exec_ranges` 之前 —— 理由：Dobby 会改写 so 可执行段，检测方拿磁盘比 CRC 能发现，注册完立刻 `ensure_image_container()`。
- 区间表必须保持按 `begin` 升序（`touches_image` / `sanitize_memory` 全靠二分定位）；新增区间用**手写插入排序**（`crc_image.cpp:679-688`）而不是 `std::sort` —— 一个 so 通常 3~4 段，插入排序更省且不需要比较器函数对象。

### 匿名 svc 跳板桥（`crc_svcbridge.cpp`）

检测方 `mmap` 一页写入 `orr x8,xzr,x6; svc #0; ret` 再 `mprotect` 成 r-x 后调用。**唯一可观察时机是那次 `mprotect`**：确认页首 12 字节特征后把页改写成 `ldr x16,#8; br x16; <gate>`。

```
检测方匿名页 (rwx → r-x 的那一刻)
        │  confirm 12-byte stub signature
        ▼
patch_stub_page()  (crc_svcbridge.cpp:141)  改写为 ldr x16,#8; br x16; <gate>
        │  ⚠️ 必须 mprotect(PROT_READ|PROT_EXEC) 还回去
        │     （曾留 rw → 检测方调用必 SIGSEGV）
        ▼
gate asm: 保持 bl + 显式恢复 sp
        ⚠️ 不要优化成尾调用 b（栈参数占 [sp,#16)，尾调用会把参数区留栈上）
        │
        ├─ 换路径 / 伪造身份
        └─ gate 直连 __NR_getdents64（补读循环 + Io::filter_dirent_buffer）
```

- **巡检线程 `stub_watchdog_main()`（`crc_svcbridge.cpp:580`）**：`sweep_anonymous_stubs()`（`:269`）枚举匿名小映射（非 `/` 开头、含 r-x、≤256KB、每轮 ≤4096 页、一次 `read_self_memory` 读 16KB 窗口逐页匹配）+ `instrument_probe_modules()`（`:534`）；节奏前 5s 50ms → 45s 200ms → 之后 1s，按 `instrumented_library_count()>0 ? 5 : 1` 自适应。
- `collect_svc_site`（`:348`）**必须放行 `syscall_number == -1`**（检测方把号放 `x8`，静态解不出）。
- **`on_probe_svc_site()`（`:324`）语义 = 框架 `on_syscall_instruction`**：`is_syscall_intercepted` 快路径 → `__NR_mprotect` 先 `Syscall::Hooks::on_mprotect_syscall` → `dispatch_svc_observers`。**不要写自定义 switch** —— `DobbyInstrument` 对同一地址只成功一次，crc 抢在 [05-syscall.md](./05-syscall.md) 模块之前装时，框架的其它观察者必须继续生效。站点安装复用框架四道校验；`remember_patched_site()`（`:306`）对失败也记（`kMaxPatchedSites=256`，`g_patched_sites` 在 `:287`，site 表从尾部往前扫）。
- **已注册 8 个 svc 观察者**：`mprotect` / `pkey_mprotect` / `openat` / `openat2` / `newfstatat` / `fstat` / `statx` + `crc_filehook` 另 1 处 `openat`（见 [05-syscall.md](./05-syscall.md) 的 `kMaxSvcObservers=16`）。
- `crc_filehook.cpp` 的 `match_module()` 只对 `via_map_files` 走 `newfstatat`；普通路径 basename + 精确路径两级判定（有意省 syscall）；相对路径先 `readlink("/proc/self/fd/<dirfd>")`（去 `" (deleted)"`）拼绝对路径，`AT_FDCWD` 相对路径不处理。

### 视图修正层（`io/view_filter.cpp` + `crc_viewhook.cpp`）

`Crc::install_view_filters()`（`crc_viewhook.cpp:218`）是四过滤器的**唯一注册者**（`:227-230`）：

| 过滤器 | 修正 |
|---|---|
| `Io::set_fd_stat_filter(&on_fd_stat)` | `hooked_fstat`（`io/hooks_stat.cpp`）归还真实模块 stat |
| `Io::set_fd_statx_filter(&on_fd_statx)` | `statx` 同上 |
| `Io::set_path_view_filter(&on_path_view)` | `readlink` / `stat(镜像路径)` 归还真实模块路径 |
| `Io::set_dirent_hide_filter(&on_dirent_hide)` | `hooked_getdents64`（`io/hooks_dir.cpp`）藏 `.artwork` 与 `.art_cache_*` |

> `getdents64` 现在 `force_inline=false`（`kPathHooks[]` 全部默认参数），即 **libc `readdir` 内部直接调用不再被拦** —— 见 [03-io-redirect.md](./03-io-redirect.md)。
> **`filter_dirent_buffer` 返回 0 不等于 EOF**：某批目录项可能全被隐藏，两处调用点必须补读循环 `Io::kDirentFilterRetries = 8`（声明 `io/io.h:325`，循环在 `io/hooks_dir.cpp:123`），轮数用尽才当 EOF；读文件名必须压在记录边界内（`d_reclen` 后填充未必 NUL）。
> **`sanitize_memory` 读失败不清零**：原来 `memset(out, 0, ...)` 会自证「这段被改过」。

### 加载时同步插桩

- `Syscall::register_library_load_observer`（声明 `syscall/syscall.h:195`，容量 `kMaxLibraryLoadObservers = 4` 在 `:59`）：在 `__loader_dlopen` / `__loader_android_dlopen_ext` 的 replacement 里**于调用方拿到句柄之前同步分发**（再 `enqueue_scan` 交给后台 worker 做 svc 扫描）。原因：Android linker 在 `dlopen` 内部跑 `DT_INIT`，所以挡的是「调用方拿到句柄之后的第一件事」（对 JNI 库即 JNI 注册 + Java→native 调用）。**别挪到后台线程**。历史：旧实现在调用方 `bl dlopen` 的返回点下 `DobbyInstrument` 做同步分发，xDL 后调用方从 `<anonymous>` 变成命名库，这条路径暴露出栈写坏（22:59 `libc: stack corruption detected`），现改为替换 linker 的 `__loader_*`（显式透传 `caller_addr`，命名空间语义不变）。
- crc 侧 `on_library_loaded(path)`（`crc_svcbridge.cpp:477`）：`is_app_so_path` → `instrument_library(path)`（先 `add_image_module` 再 `scan_exec_ranges` 装 `mprotect`/`openat`/`openat2`/`newfstatat`/`fstat`/`statx` 站点）→ 顺手 `sweep_anonymous_stubs()`（`:506`）；`Crc::install_svc_bridge()` 末尾先对已加载库同步跑一次 `instrument_probe_modules()`（`:973`）。
- 并发 `g_scanned_libraries` / `g_sites_instrumented` / `g_patched_sites` 由 `std::recursive_mutex g_instrument_mutex`（`:346`）串起。

### 总开关：只剩「注册与否」一个

| 历史环境变量 | 状态 |
|---|---|
| `BOX_CRC_DISABLE=1` | **已删除**（crc 未注册时本就无意义） |
| `BOX_CRC_FILE_REDIRECT=0` | **已删除**（磁盘侧重定向已默认开启，无 env 门控、无运行期开关） |
| `BOX_CRC_MODULES` | **已删除**（目标固定 `libc.so,libart.so`） |

`Crc::file_redirect_enabled()` 这个运行期查询函数也**已删除** —— 唯一还能查的是 `file_hooks_installed()` / `memory_hooks_installed()` 这类「装没装上」的事实询问，不是开关。

因此 `preload.cpp` 的 `register_builtin_modules()` **有没有那行**才是唯一门控（当前：没有）。这也符合本次重构的总原则：**能力集合编译期固定，运行期不带开关**。

## 硬约束 / 陷阱（速查）

- 新增 `.cpp` 必须同步改 `Bcore/box-native/src/main/jni/CMakeLists.txt` 的 `BOX_CRC_SOURCES`（7 个显式列举）。**头文件只有 `crc/crc.h` 一个**，不要再建 `crc_xxx.h`。
- **默认未激活**：`register_builtin_modules()` 里没有 crc 行；启用前先核对源码，别只信 `AGENTS_MEMORY.md §4.6`。
- 判断「要不要伪装内存」一律走 `Crc::image_container_active()`。
- 不保留常开 fd；镜像文件名解析不用 `sscanf`；重建节流 250ms 别删。
- `patch_stub_page` 改完必须 `mprotect(PROT_READ|PROT_EXEC)` 还回；gate 保持 `bl` + 显式恢复 sp。
- `on_probe_svc_site` 不写自定义 switch；`collect_svc_site` 放行 `-1`。
- `image_module_at()` / `image_ranges()` 内部指针只在当前调用栈有效，跨线程用 `copy_*`。
- `filter_dirent_buffer` 返回 0 要补读（`kDirentFilterRetries=8`）；`sanitize_memory` 读失败不清零。
- `on_library_loaded` 必须同步分发，别挪后台线程。
- 代码风格沿用两个 jni 树里其它模块：**零 lambda / 零 `std::function` / 零变参模板 / 零 `std::unique_ptr`**；`std::thread` 已改 `pthread_create(PTHREAD_CREATE_DETACHED)`（巡检线程就是从这儿起的），`std::condition_variable` 的谓词改成 deadline `while` 循环。

## 延伸阅读

- [./03-io-redirect.md](./03-io-redirect.md) — `io/view_filter.cpp` 四过滤器、`hooked_fstat` / `hooked_getdents64`、`kDirentFilterRetries`
- [./05-syscall.md](./05-syscall.md) — `register_svc_observer` / `register_library_load_observer`、四道校验、`read_self_memory`
- [../50-guides/03-config-and-env.md](../50-guides/03-config-and-env.md) — 「配置一律走 clientconfig」，`BOX_CRC_*` 全部已移除
- [../../AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md) — §4.6 crc 全量（**「当前已注册」条目已过时，以 `preload.cpp` 为准**）
