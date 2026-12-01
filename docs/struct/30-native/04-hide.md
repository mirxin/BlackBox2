# 04 · 反检测视图层（`hide/`）

> 本文讲 `Bcore/box-native/src/main/jni/hide/`：对「检测方看到的视图」做过滤与伪装。这是 Native 层与检测/对抗最贴近的模块，但有一条不可动摇的边界。

> **总原则（原样保留）**：**hide 只改别人看到的视图，绝不碰真实内存布局。**

## 职责 / 定位

- 让访客进程读 `/proc/self/maps`、枚举模块、读系统属性时，看不到注入库的痕迹、看到一台「新设备」；
- **不**改真实映射、不改 link_map、不改内存字节；
- 优先级 `hide=100` 最先注册（见 [01-overview.md](./01-overview.md)），必须先于 `syscall` 装好 `dl_iterate_phdr` 过滤（否则访客 so 被 `dlopen` 时框架模块已经暴露）；
- `link=0` 最先注册，拿到 service 下发的框架名单后接管 hide 的 maps 行过滤器（见 [07-link-channel.md](./07-link-channel.md)）。

## 文件 → 职责

hide 现在是 **1 个头 + 5 个 `.cpp`**，全部平铺在 `hide/` 下：

| 文件 | 职责 |
|---|---|
| `hide/hide.h` | **唯一的公共头**，`class box::Hide` 的静态成员：三个回调类型（`MapsLineFilter` / `ReadSink` / `FdCloseSink` / `ExtraDisguiseMatcher`）与对应 setter、`has_map_read_hook()` / `has_fd_close_hook()`、`install_map_hider()` / `verify_map_view()`、`install_fake_prop_hooks()` / `set_fake_property()` / `clear_fake_properties()`、`apply_fake_build(JNIEnv*)`、`install_phdr_hider()` / `phdr_hider_installed()`、`preload_init()` |
| `hide/hide_init.cpp` | `preload_init()` 三步装配；`own_library_dir()`（`dladdr` + `rfind('/')`） |
| `hide/map_hider.cpp` | hook libc `read`（+`close`/`lseek` 维护 fd 缓存），对 `/proc/self/maps` 等读取结果**行过滤**；挂点全集、fail-open、`verify_map_view()` 自检 |
| `hide/phdr_hider.cpp` | hook `dl_iterate_phdr` / `__loader_dl_iterate_phdr`，隐藏本库目录与框架目录下的模块；`set_extra_disguise_matcher` 挂点 |
| `hide/fake_prop.cpp` | hook 三个属性**取值**入口，让访客读到伪造的 `ro.*` 属性 |
| `hide/fake_build.cpp` | JNI `SetStaticObjectField` 覆写 `android.os.Build.BRAND` / `MODEL` / `DEVICE` 等字段 |

> `hide/hide_policy.{h,cpp}` 与 `hide/memory_hider.{h,cpp}` **已被删除**，不要在任何文档/代码里引用它们。

## 策略：编译期常量，运行期没有开关

hide 的每一项能力都是**无条件编译期行为**，运行期**没有任何掩码、没有 `set_*_enabled`、没有 JNI 入口**：

| 能力 | 实现 | 状态 |
|---|---|---|
| `/proc/self/maps`、`smaps` 行过滤 | `map_hider.cpp` + `Hide::MapsLineFilter`（名单由 link 下发） | **常开** |
| `dl_iterate_phdr` 模块伪装 / 隐藏 | `phdr_hider.cpp` | **常开** |
| 系统属性伪造 | `fake_prop.cpp` | **常开** |
| `android.os.Build` 伪造 | `fake_build.cpp`（JNI 调用 `native_fakeBuild`） | **常开**（需 ART） |

**已永久移除、不要重新引入的能力**：

- **maps 相邻 VMA 合并**（旧 `kHideMapsMerge`）：改写分区拓扑，让所有按 maps 工作的扫描器看到自相矛盾的地址空间；
- **内存段换匿名页**（旧 `kHideMemoryReplace`，即 `memory_hider.cpp`）：`mmap` 匿名 + `memcpy` + `mprotect` + `mremap(MREMAP_FIXED)`，让文件后备的 exec/data 段变匿名 —— 对扫描器就是「凭空多出的 A 区间」，且与 linker 的 `link_map` 记账脱钩（不可 `dlclose`），实测长期 `replaced 0`，纯风险无收益；
- **跨进程 maps 隐藏**（旧 `kHideMapsCrossProcess`）：读别人进程 maps 的基本只有内存扫描器，动它等于直接打 GameGuardian 的要害；
- **7 位 `uint32_t` 掩码与整套策略机**：`hide_policy.h` 的位定义、`std::atomic<uint32_t> g_features`、`normalize()` 两条不变量、`apply_hide_environment()`、`hide_features()` / `set_hide_features()` / `hide_feature_enabled()` / `hide_features_to_string()` 全部删除；
- **JNI 运行期入口**：`VMCore.native_setHideFeatures(int)` / `native_getHideFeatures()` 及其 7 位掩码 javadoc 已从 `vmcore.cpp` 与 `VMCore.java` 中删除（见 [08-vmcore-and-lsplant.md](./08-vmcore-and-lsplant.md)）。

> 为什么不留开关：这些能力互相牵制（合并要依赖行过滤、换匿名页要依赖合并后的拓扑），运行期随意改会产出「一半改写一半原始」的视图，比不改更容易被抓。改成编译期常量后，唯一还能在运行期变化的只有**隐藏名单**（link 下发），那走的是 `Hide::set_maps_line_filter` 的函数指针槽，不是开关。

## `map_hider`：视图改写的核心

hook libc `read`（并用 `close`/`lseek` 维护 fd 状态缓存），对 `/proc/self/maps`、`/proc/<pid>/maps`、`/proc/self/task/<tid>/maps` 的读取结果做**行过滤**（只删行 / 改行，不造行、不动区间）。

### 挂点全集（`hide/hide.h`）

| 挂点 | 用途 |
|---|---|
| `set_maps_line_filter(MapsLineFilter)` | 行级改写/隐藏挂点，给其它模块（link / crc）用，避免多个模块重复 inline hook 同一个 `read` |
| `set_read_sink(ReadSink)` | 非 maps fd 的 read 完成后回调（crc 用它把 `/proc/<pid>/mem` 读还原成磁盘镜像） |
| `set_fd_close_sink(FdCloseSink)` | fd 即将 close 时失效缓存，防 fd 号复用误判 |
| `has_map_read_hook()` / `has_fd_close_hook()` | 别的模块据此决定复用本模块 read hook 还是自己装 |
| `install_map_hider()` | 装 `read` / `close` / `lseek` 三个 hook，返回实际安装数；**末尾自动跑一次自检** |
| `verify_map_view()` | 三份快照自检（见下） |

> **没有 `set_map_hider_enabled(bool)`**。旧版的运行期开关与配套的「欠字节排空」机制（`drain_or_passthrough` / `collapse_output`）已整体删除：装不上就只 `LOGW` 降级，装上了就一直生效。

### 热路径与 fail-open（硬要求）

- `MapsLineFilter = bool (*)(std::string &line)` 在 **read 热路径**被调用：实现必须**无锁、不阻塞、不可再调 libc `read`**（会重入）。
- `handle_line_guarded()` 把每行处理包在 `try/catch` 里：抛异常 → `mark_broken()`（只 `LOGW` 一次）→ **原样交回**。宁可漏隐藏，绝不能少字节。`out.erase` 等可能抛的操作单独包 `try/catch`，失败 `clear()`。
- **被丢弃的行同样要 flush**：否则待输出队列顺序与内核偏移错位。`smaps` 头行被隐藏时 `suppress_details` 置位，后面的明细行一起丢掉。
- `read` 里**任何分支不许 `return 0` 冒充 EOF**：原来「fd 被回收」分支返回 0 已改成把 chunk 原样 `memcpy` 出去 —— 少字节会让解析器读半行/错位的 maps。
- **快路径**：行过滤器为 `nullptr` + 无 read sink + 该 fd 无转换状态时，直接 `passthrough_read()`，一次 `readlinkat` 都不做。
- **`fd` 号复用必须重新确认**：`dup2`/`dup3`、`close_range`、裸 `syscall(SYS_close)` 都不经过 close hook，`g_streams[fd]` 会残留上一次的 maps 流。因此每次命中缓存都再 `classify_fd(fd)` 一次，类型不符就无锁清槽（**对象不 delete 只遗弃**，别的线程可能已取到裸指针）。`kernel_position` 用来识别「fd 号被复用成新文件」。

### 锁序铁律

```
classify_fd          → 裸 readlinkat（不取锁）
lookup_stream        → 不取锁
向内核 read          → 锁外
release_stream delete→ 锁外
```

否则触发 ART CMC GC 的 userfaultfd 锁序反转：`"userfaultfd: MOVE ioctl seems unsupported"` + **SIGBUS**。这是实测事故，不是风格建议。`g_install_mutex` 与 `g_mutex` 也必须分开（安装 hook 时 Dobby 内部的 read 会递归进 `g_mutex`）。

### `verify_map_view()` 三份快照

```
原始快照 sys_read(/proc/self/maps)  ─┐
hook 视图（经本模块 read）           ├─ invariant: hook 视图里每个 start-end token
原始快照 sys_read(/proc/self/maps)  ─┘              必须在两份原始快照里出现过
```

- **invariant**：被隐藏的行可以缺席，但**不允许凭空多出一段**（扫描器按伪造区间去读内存会读到从没见过的地址）；
- 用**两份**原始快照是因为 maps 是活视图，两次读取之间随时有 mmap/munmap，只看一份会把新加载的模块误判成伪造区间；只在一份里都没有时才 `LOGE`；
- 读不到 / 读失败视为环境限制 → 返回 `true`（避免 fd 耗尽之类报假警）；
- **自动调用点**：`Hide::install_map_hider()` 装完三个 hook 后**立刻跑一次** `verify_map_view_impl()`，失败只 `LOGE("map hider: self-check failed; memory view is inconsistent")`（没有可以降级到的状态，只报错）；
- **外部调用点**：`link/link_hidden.cpp` 的隐藏名单发布路径（行过滤器刚生效、第一次真正改写视图时）会再调一次 `Hide::verify_map_view()`；`Hide::verify_map_view()` 是包了 `try/catch` 的版本 —— 自检要拼整份 maps 文本，OOM 是现实可能，异常绝不能跨出 C 接口。

## 其余三个子模块

**`phdr_hider`**：hook `dl_iterate_phdr`（优先 libc 符号 → `__loader_dl_iterate_phdr` → 从 libc 入口 `b` 解目标），隐藏**本库目录**与 `/virtual/cache/`、`/virtual/system/`、`/files/.shim/` 下的模块；框架自己的回调（`dladdr` 落在宿主库目录内）直通，否则 syscall 模块自己也扫不到访客 so；`filtered_callback` 传的 `size` 必须是**复制后**的大小（对方头文件更新会导致回调读越界）。两处安装都用 `force_inline = true`（`hide/phdr_hider.cpp:164` 的 `Installer::hook(...)`、`:196` 的 `Hook::Install` 字面量）—— 见 [02-hook-backend.md](./02-hook-backend.md)。`set_extra_disguise_matcher` 供 link 下发额外伪装判定。

**`fake_prop`**：只 hook 三个**取值**入口 —— `__system_property_get` / `__system_property_read` / `__system_property_read_callback`，且**不接管 `__system_property_find`、不自造 `prop_info`**：`find` / `serial` / `wait` / `foreach` / `find_nth` **一律不动**，交出去的永远是真正的 `prop_info`。理由（两轮崩溃后的最终结论）：把表项当 `prop_info*` 返回是类型混淆面，`__system_property_serial` 在本机根本装不上（Dobby 要 16 字节补丁空间），任何绕过我们 hook 的调用方都会按 bionic 布局解析别人的字节；`wait` 更糟，它把 `&pi->serial` 交给 `__futex_wait`。代价是已知盲区：`foreach`/`find_nth` 遍历仍看到真实值。
- **值复制的字节数必须复刻 bionic**：`__system_property_get(name, value)` **没有长度参数**，调用方缓冲区开多大全由「真实值多长」隐含决定，bionic 只写 `strlen+1`（不补齐）。所以 `copy_value` 里**不许用 `strncpy`**（它会补齐到满 `dest_size`），只能 `strnlen` + `memcpy` + 单 NUL。
- **读路径无锁**：表项用 `version` 做 seqlock（奇数 = 正在改写），读者一次都不碰写锁。fork 后子进程只带走一条线程，锁若被别的线程持有则永远解不开；表项地址固定、定长数组，读者只可能读到「旧值」或「写一半的值」，不会越界。
- **hook 体内不许打日志**：liblog 判级别时自己就读系统属性，等于递归回调；trampoline 还没发布时递归是无界的（爆栈）。所有 LOGx 只在 `set_fake_property` / `do_install` 里、且**一律在锁外**。
- 伪造值长度硬上限只有 `kMaxFakeValueLength`（= `PROP_VALUE_MAX`，92），**没有**也不会去和真实值比长度。

**`fake_build`**：JNI `SetStaticObjectField` 覆写 `android.os.Build` 的 `BRAND` / `MANUFACTURER` / `MODEL` / `PRODUCT` / `DEVICE` / `BOARD` / `HARDWARE`（JNI 写 `final` 字段是合法的）。入口是 `VMCore.native_fakeBuild()` → `Hide::apply_fake_build(JNIEnv*)`，必须在 ART 已启动的 Java 进程里调用。

## 初始化顺序（`hide/hide_init.cpp` 的 `Hide::preload_init()`）

```
install_map_hider()                    ← 装 read/close/lseek + 末尾自动自检
        │  返回 0 → LOGW 降级（maps 保持未过滤，内存扫描不受影响）
        ▼
install_fake_prop_hooks()              ← 三个属性取值入口
        ▼
own_library_dir()  →  install_phdr_hider(dir)
                                       ← 必须早于 syscall 扫描、早于访客 so dlopen
```

三步都是无条件执行、每一步都打 `LOGI`；`map hider` 返回 0 个 hook 时只 `LOGW` 降级，不当致命错误。**没有 `apply_hide_environment()`、没有策略跳过分支、没有 memory hider 那一步。**

```
Hide::preload_init()  由 preload.cpp 的 register_builtin_modules() 注册，priority=100
  优先级 link=0 ──► link 最先注册，拿到 clientconfig 与隐藏名单后再轮到 hide
```

## 硬约束 / 陷阱（速查）

- **总原则**：只改视图，不碰真实内存布局。这条现在由「能力集合固定」保证 —— 破坏性隐藏（VMA 合并 / 换匿名页 / 跨进程）已从代码里删除，不要重新引入。
- 新增 `.cpp` 必须同步改 `Bcore/box-native/src/main/jni/CMakeLists.txt` 的 `BOX_HIDE_SOURCES`（5 个显式列举）。
- **不要**再加任何运行期开关（`set_map_hider_enabled` / `set_hide_features` / 掩码 / JNI 入口）。需要换行为就改源码里的常量。
- 行过滤器必须无锁、不阻塞、不再调 libc `read`；`read` 任何分支不许 `return 0` 冒充 EOF。
- 锁序固定：`classify_fd` 裸 `readlinkat` / `lookup_stream` 不取锁 / 向内核 read 锁外 / `release_stream` delete 锁外；`g_install_mutex` 与 `g_mutex` 分开。
- fd 号复用必须重新 `classify_fd` 确认；清槽只遗弃不 delete。
- `phdr_hider` 的两处 `force_inline` 不能改成普通 PLT（linker 里的符号按 callee 解析不到）。
- `verify_map_view()` 现在由 `install_map_hider()` 自动调用一次；外部再调时用包了 `try/catch` 的 `Hide::verify_map_view()`，别直接调内部实现。

## 延伸阅读

- [./07-link-channel.md](./07-link-channel.md) — `kSockSetHiddenLibraries` 下发隐藏名单、接管 `set_maps_line_filter`、`verify_map_view()` 调用点
- [./02-hook-backend.md](./02-hook-backend.md) — `force_inline` 三处使用点、`box::Config` 的名单表
- [../50-guides/03-config-and-env.md](../50-guides/03-config-and-env.md) — `BOX_VPID` 与「配置一律走 clientconfig」
- [../../AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md) — §4.4 hide 全量、§8 策略层删除与「破坏性隐藏已移除」
