# 04 · 反检测视图层（`hide/`）

> 本文讲 `Bcore/box-native/src/main/jni/hide/`：对「检测方看到的视图」做过滤与伪装。这是 Native 层与检测/对抗最贴近的模块，但有一条不可动摇的边界。

> **总原则（原样保留）**：**hide 只改别人看到的视图，绝不碰真实内存布局。**

## 职责 / 定位

- 让访客进程读 `/proc/self/maps`、枚举模块、读系统属性时，看不到注入库的痕迹、看到一台「新设备」；
- **不**改真实映射、不改 link_map、不改内存字节（那是 `memory_hider` 这个默认关闭的可选项，且它的后果被明确标注为「破坏性」）；
- 优先级 `hide=100` 最早注册（见 [01-overview.md](./01-overview.md)），必须先于 `syscall` 装好 `dl_iterate_phdr` 过滤（否则访客 so 被 `dlopen` 时框架模块已经暴露）；
- `link=0` 最先注册，拿到 service 下发的框架名单后接管 hide 的 maps 行过滤器（见 [07-link-channel.md](./07-link-channel.md)）。

## 文件 / 子目录 → 职责

| 文件 | 职责 |
|---|---|
| `hide/hide_policy.{h,cpp}` | **唯一开关表**：8 位 `uint32_t` 掩码、默认值、`normalize()` 两不变量、`parse_hide_features()` / `apply_hide_environment()` / `hide_features()` / `set_hide_features()` / `hide_feature_enabled()` |
| `hide/hide_init.{h,cpp}` | `preload_init()` 初始化顺序；`own_library_dir()`；内存替换循环遍历 `box::config` 的 hidden 表（不再是本地常量） |
| `hide/map_hider.{h,cpp}` | hook libc `read`（+`close`/`lseek` 维护 fd 缓存），对 `/proc/self/maps` 等读取结果**行过滤 / 相邻 VMA 合并**；挂点全集、fail-open、`verify_map_view()` |
| `hide/memory_hider.{h,cpp}` | `replace_module_mappings()`：把注入库映射换成匿名映射（`mmap` 匿名 + `memcpy` + `mprotect` + `mremap(MREMAP_FIXED)`）；**默认关闭** |
| `hide/phdr_hider.{h,cpp}` | hook `dl_iterate_phdr` / `__loader_dl_iterate_phdr`，隐藏本库目录与框架目录下的模块；`set_extra_disguise_matcher` 挂点 |
| `hide/fake_prop.{h,cpp}` | hook 属性读取入口，让访客读到伪造的 `ro.*` 属性 |
| `hide/fake_build.{h,cpp}` | JNI `SetStaticObjectField` 覆写 `android.os.Build.BRAND` / `MODEL` / `DEVICE` |

## 策略表：`hide_policy`

`hide_policy.h:33-40` 定义 **8 位** `uint32_t` 掩码，这是全模块唯一的开关来源：

| 位 | 常量 | 默认 | 作用 / 为何如此 |
|---|---|---|---|
| `1u<<0` | `kHideMapsFilter` | **开** | `/proc/self/maps` 行过滤（只删点名的行，不造新行） |
| `1u<<1` | `kHideMapsMerge` | 关 | 相邻 VMA 合并成一行（分区拓扑被改写，内存扫描器扫不到东西，风险高） |
| `1u<<2` | `kHideMapsCrossProcess` | 关 | 跨进程 maps 隐藏（读别人进程 maps 的基本只有内存扫描器，默认不招惹） |
| `1u<<3` | `kHideMemoryReplace` | 关 | 换匿名映射（破坏性，默认关） |
| `1u<<4` | `kHideProbeModule` | 关 | 整条删 `libvat_native.so` 等探针模块 |
| `1u<<5` | `kHideModuleDisguise` | **开** | `dl_iterate_phdr` 模块伪装 |
| `1u<<6` | `kHideFakeProp` | **开** | 伪系统属性 |
| `1u<<7` | `kHideFakeBuild` | **开** | 伪 `android.os.Build` |

- `kHideAllFeatures`：全 8 位 = 旧行为（历史 `BOX_HIDE_PROFILE=full`）；
- `kMinimalHideFeatures = kHideMapsFilter`（`hide_policy.h:48`）；
- **`kDefaultHideFeatures = kHideMapsFilter | kHideModuleDisguise | kHideFakeProp | kHideFakeBuild`**（`hide_policy.h:56-57`）—— 不含 cross-process。

**`normalize()` 两条不变量**（`hide_policy.cpp`）：

1. **没有 maps-filter 就不能有 merge / mem-replace**（`features &= ~(kHideMapsMerge | kHideMemoryReplace)`）—— 这两项都依赖 maps 行过滤那套 read hook；
2. **开 merge 必带 cross-process**（否则合并后的拓扑只对当前进程可见，反而更假）。

### 策略来源（历史：四个环境变量按序叠加）

> 旧实现 `apply_hide_environment()` 曾按固定顺序读 `BOX_HIDE_PROFILE` / `BOX_HIDE_FEATURES` / `BOX_HIDE_OFF` / `BOX_HIDE_ON` 四个变量并叠加，最后 `normalize()`。**这四个变量已在精简 env 依赖时移除**：`apply_hide_environment()` 现在只落定编译期默认策略 `kDefaultHideFeatures`，运行期改动一律走 `set_hide_features`（JNI），策略由 link service 按 vpid 下发给访客。下面的 spec 语法仍适用于 `setHideFeatures` 的程序化解析：

```
BOX_HIDE_PROFILE=minimal|default|full      → 选定基线集合   （历史）
BOX_HIDE_FEATURES=<spec>                   → kReplace（整份替换）  （历史）
BOX_HIDE_OFF=<spec>                        → kDisable（按位关）  （历史）
BOX_HIDE_ON=<spec>                         → kEnable（按位开）  （历史）
                    ↓
              normalize() 两不变量
```

- `<spec>` 用 `, / 空格 / + / | / ;` 切分；`-x` / `--x` 前缀表示关；
- 名字别名：`maps-filter`（`maps`,`mapfilter`,`filter`,`hiddenlibs`）、`maps-merge`（`merge`,`coalesce`）、`maps-cross-process`（`crossproc`,`cross`）、`mem-replace`（`mem`,`memory`,`anon`,`memreplace`）、`probe-module`（`probe`,`vat`）、`module-disguise`（`disguise`,`phdr`,`name`）、`fake-prop`（`prop`,`property`）、`fake-build`（`build`）；
- 集合名 `all`/`full`、`none`/`off`/`0`、`default`、`minimal`，另可直接给十进制 / `0x` 掩码；
- 未知 token 只 `LOGW`，不报错、不中断。

**运行期改写**：`VMCore.setHideFeatures(int)` / `getHideFeatures()`（JNI → `set_hide_features()`）。改完会**重跑自检**（`verify_map_view()`），已装的 hook **不卸载** —— 关掉某项只是让回调不再改写内容。`hide_policy.cpp` 的 `g_features{kDefaultHideFeatures}` 是进程内初值。

**策略下发**：历史上是 exec 链注入 `BOX_HIDE_FEATURES` 继承；现已改为只下发 `BOX_VPID`，hide 策略由 link service 按 vpid 下发（见 `docs/link.md` 与 `03-config-and-env.md` §2.2）。

## `map_hider`：视图改写的核心

hook libc `read`（并用 `close`/`lseek` 维护 fd 状态缓存），对 `/proc/self/maps`、`/proc/<pid>/maps`、`/proc/self/task/<tid>/maps` 的读取结果做**行过滤 / 相邻 VMA 合并**。

### 挂点全集（`map_hider.h`）

| 挂点 | 用途 |
|---|---|
| `set_maps_line_filter(MapsLineFilter)` | 行级改写/隐藏挂点，给其它模块（link / crc）用，避免多个模块重复 inline hook 同一个 `read` |
| `set_read_sink(ReadSink)` | 非 maps fd 的 read 完成后回调（crc 用它把 `/proc/<pid>/mem` 读还原成磁盘镜像） |
| `set_fd_close_sink(FdCloseSink)` | fd 即将 close 时失效缓存，防 fd 号复用误判 |
| `has_map_read_hook()` / `has_fd_close_hook()` | 别的模块据此决定复用本模块 read hook 还是自己装 |
| `verify_map_view()` | 三份快照自检 |
| `set_map_hider_enabled(bool)` | 运行期开关（**不是立刻透传**，见下） |

### 热路径与 fail-open（硬要求）

- `MapsLineFilter = bool (*)(std::string &line)` 在 **read 热路径**被调用：实现必须**无锁、不阻塞、不可再调 libc `read`**（会重入）。
- `handle_line_guarded()`（`map_hider.cpp:442`）把每行处理包在 `try/catch` 里：抛异常 → `mark_broken()`（只 `LOGW` 一次）→ **原样交回**。宁可漏隐藏，绝不能少字节。`out.erase` 等可能抛的操作单独包 `try/catch`，失败 `clear()`。
- **被丢弃的行同样要 `flush_pending()`**：否则待输出队列顺序与内核偏移错位。`can_merge` 要求 `next.start == previous.end`，跨空洞不可能合并，别拿它当「不用 flush」的理由。
- `pending_raw` 保存合并条目的原文；收尾必须 `flush_pending_by_policy()`（`map_hider.cpp:321`）：**merge 开 → `flush_pending()`**，**merge 关 → `flush_pending_verbatim()` 逐行吐原文**。
- **5 处 `drop_pending()`**：`handle_line_guarded` catch、`process_lines` 最终 catch、`reset_stream`、`hooked_read` 的 kernel_position 不一致重置、`hooked_read` append 失败。每一处都对应「这条流已经不可信，丢弃待输出字节比交出错误内容安全」。
- `read` 里**任何分支不许 `return 0` 冒充 EOF**：原来「fd 被回收」分支返回 0 已改成把 chunk 原样 `memcpy` 出去。关掉改写后走 `drain_or_passthrough()`（`:759`）：`classify_fd` 锁外 `readlinkat` 确认 fd 仍是同一种 maps 文件 → 锁内 `collapse_output` 把 `flush_pending_verbatim` + raw 尾巴并进 `out` → 吐剩余字节；交完**只 CAS 清自己那一格、不 delete**（防 UAF）。
- **快路径 `passthrough_read()`**（`:725`）：行过滤器为 `nullptr` + 未开 merge + fd 无转换状态时，**一次 `readlinkat` 都不做**。

### 锁序铁律

```
classify_fd          → 裸 readlinkat（不取锁）
lookup_stream        → 不取锁
向内核 read          → 锁外
release_stream delete→ 锁外
```

否则触发 ART CMC GC 的 userfaultfd 锁序反转：`"userfaultfd: MOVE ioctl seems unsupported"` + **SIGBUS**。这是实测事故，不是风格建议。

### `verify_map_view()` 三份快照

`map_hider.cpp:1134` / `:1260`：

```
原始快照 sys_read(/proc/self/maps)  ─┐
hook 视图（经本模块 read）           ├─ invariant: hook 视图里每个 start-end token
原始快照 sys_read(/proc/self/maps)  ─┘              必须在两份原始快照里都出现过
```

- **invariant**：被隐藏的行可以缺席，但**不允许凭空多出一段**（扫描器按伪造区间去读内存会读到从没见过的地址）；
- **merge 开时跳过**（拓扑本就被有意改写，会误报）；
- 读不到 maps 返回 `true`；
- **两个调用点**：`link/link_hidden.cpp` 的 `set_hidden_libraries()` 与 `VMCore.setHideFeatures()`；失败即 `set_map_hider_enabled(false)` + `LOGE` 降级。

## 其余三个子模块

**`memory_hider`**：遍历 `box::config` 的 hidden 表（短名，运行时由 link service 下发，见 [07-link-channel.md](./07-link-channel.md) 的「框架名单」），`replace_module_mappings()` 换匿名映射。它会**改变段的后备身份**（maps 里路径消失、区间变匿名），对任何按 maps 扫描的工具都是破坏性的，且**默认关闭、实测长期 `replaced 0`** —— 纯风险无收益，只在 `setHideFeatures` 显式打开 `kHideMemoryReplace` 时执行（历史上是 `BOX_HIDE_PROFILE=full`）。

**`phdr_hider`**：hook `dl_iterate_phdr`（优先 libc 符号 → `__loader_dl_iterate_phdr` → 从 libc 入口 `b` 解目标），隐藏**本库目录**与 `/virtual/cache/`、`/virtual/system/`、`/files/.shim/` 下的模块；框架自己的回调（`dladdr` 落在宿主库目录内）直通；`filtered_callback` 传的 `size` 必须是**复制后**的大小。两个 `force_inline` 点在 `phdr_hider.cpp:210`（`dl_iterate_phdr`）与 `:242-244`（`__loader_dl_iterate_phdr`，`callee="ld-android.so"`）—— 见 [02-hook-backend.md](./02-hook-backend.md)。`kHideModuleDisguise` 关时直接 `bridge->callback` 不碰 `dlpi_name`；`kHideProbeModule` 关（默认）不再整条删探针模块（名单见 `box::config` 的 probe 表，默认 `libvat_native.so`）。`set_extra_disguise_matcher` 供 link 下发额外伪装判定。

**`fake_prop` / `fake_build`**：hook 属性读取入口 + JNI `SetStaticObjectField` 覆写 `android.os.Build.BRAND` / `MODEL` / `DEVICE`（JNI 写 `final` 字段是合法的）。`hooked_find` 把自己造出的 `prop_info*` 交调用方，因此**只有 `read_callback` 已接管时才这么做**（类型混淆面），两项分别由 `kHideFakeProp` / `kHideFakeBuild` 门控。

## 初始化顺序（`hide_init.cpp::preload_init()`，`:65`）

```
apply_hide_environment()                       ← 先定策略
        │
        ├─ map hider        仅 MapsFilter|MapsMerge        （唯一需要 hook libc read 的项）
        ├─ fake_prop        仅 kHideFakeProp
        ├─ own_library_dir()                              ← 解析框架自己的库目录
        ├─ phdr hider       仅 ModuleDisguise|ProbeModule ← 必须早于 syscall 扫描、早于访客 so dlopen
        └─ memory hider     仅 kHideMemoryReplace，否则直接 return（默认关闭）
```

每一步都打 `LOGI`；`map hider` 返回 0 个 hook 时只 `LOGW` 降级（maps 保持未过滤但内存扫描不受影响），不当致命错误。

```
hide_init.cpp:65  preload_init()
  优先级 hide=100 ──► link=500 最后注册，接管 set_maps_line_filter 并下发隐藏名单
```

## 硬约束 / 陷阱（速查）

- **总原则**：只改视图，不碰真实内存布局。`memory_hider` 是唯一例外且默认关。
- 新增 `.cpp` 必须同步改 `Bcore/box-native/src/main/jni/CMakeLists.txt` 的 `BOX_HIDE_SOURCES`（7 个显式列举，`hide_policy.cpp` 排最前）。
- 策略只从 `hide_policy` 读；别在子模块里另设开关。改默认集合要同步 `kDefaultHideFeatures` 与 `kMinimalHideFeatures`。
- `normalize()` 两不变量不能删（无 filter 清 merge/mem-replace、开 merge 必带 cross-process）。
- 行过滤器必须无锁、不阻塞、不再调 libc `read`；`read` 任何分支不许 `return 0` 冒充 EOF。
- 锁序固定：`classify_fd` 裸 `readlinkat` / `lookup_stream` 不取锁 / 向内核 read 锁外 / `release_stream` delete 锁外。
- `verify_map_view()` 失败必须 `set_map_hider_enabled(false)`；merge 开时跳过自检。
- 运行期 `set_hide_features()` 不卸载已装 hook，只让回调停止改写。
- `phdr_hider` 的两个 `force_inline` 点不能改成普通 PLT（linker 里的符号按 callee 解析不到）。

## 延伸阅读

- [./07-link-channel.md](./07-link-channel.md) — `kSockSetHiddenLibraries` 下发隐藏名单、接管 `set_maps_line_filter`、`verify_map_view()` 调用点
- [./02-hook-backend.md](./02-hook-backend.md) — `force_inline` 两处使用点、`box::config` 的名单表
- [../50-guides/03-config-and-env.md](../50-guides/03-config-and-env.md) — `BOX_HIDE_*` 四个环境变量
- [../../AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md) — §4.4 hide 全量、§8 策略层拆分与「三项危险隐藏默认关」
