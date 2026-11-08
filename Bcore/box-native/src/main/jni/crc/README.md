# crc —— libc CRC 绕过

检测方（加固 / 反作弊 / 完整性校验）最常见的做法是：

1. 从 `/proc/self/maps` 找到目标模块（libc.so、libart.so）的基址；
2. 通过 `/proc/self/mem`（或 `process_vm_readv`、`ptrace`）把模块的只读段读出来；
3. 与磁盘上的原始文件逐字节比较 / 算 CRC。

只用第 2 步时，检测方读到的就是真实内存，任何 hook 都藏不住。

本模块原本做两个方向的事，**现在只以其中一个方向为准**：

* **磁盘 → 内存（主路径）**：拦住对目标模块文件的只读打开，把它重定向到一份
  “按当前活内存生成的文件”，让检测方读到的磁盘内容与内存一致
  （`crc_snapshot.cpp` / `crc_filehook.cpp`）；
* **内存 → 磁盘（仅兜底）**：拦住进程内自读，把读到的只读段还原成磁盘字节
  （`crc_image.cpp` / `crc_memread.cpp`）。**只对镜像容器建不起来的模块生效。**

## 为什么不再双向对等

早期实现是“两个方向各挡一侧”。这是错的：两侧会互相矛盾。

设某段可执行内存的真实字节是 P（被 Dobby 打过补丁），磁盘上是 D。原来的做法是
把 `/proc/self/mem` 的读数换成 D，同时把镜像文件填成 P。检测方只要分别走两条
通道各读一次，就得到 D ≠ P —— 它不需要任何额外信息就拿到了“内存与磁盘不一致”
的结论，比完全不做伪装还糟。

更关键的是**内存侧挡不住**：检测方可以直接解引用自己地址空间里的
`region.start` 算 CRC（`libvat_native.so` 的 `crc32Of` 就是这么做的），没有
任何 syscall 可以拦。所以“内存里有什么”只能承认，事实只能是 P。

既然如此，唯一自洽的策略是让**磁盘侧也输出 P**。于是：

| 情况 | 磁盘侧 | 内存侧 |
| --- | --- | --- |
| 镜像容器建好了 | 读到 P（镜像文件） | 不改写，就是 P |
| 容器建不起来（memfd 与临时文件都失败） | 读到 D（真实文件） | 改写内存读数为 D |

两侧始终讲同一个故事。判据是 `image_container_active()`
（`crc_snapshot.h`），`sanitize_memory` 与 `touches_image` 共用它。

## 与旧实现的区别

旧实现（`shadow libc` 那一套）会重构一份影子映射，并改写 `link_map`、`DT_DEBUG`、
`dl_iterate_phdr`、`dladdr`、`getauxval`、`/proc/self/maps` 的输出。这些都在动
**进程的全局视图**，任何一处不一致都会让 ART / 动态链接器 / 崩溃展开器走到错误
分支，直接崩溃。本模块完全不碰这些：

| 旧实现 | 本实现 |
| --- | --- |
| 复制 libc 代码段到影子映射 | 不映射、不执行影子代码 |
| 改写 `r_debug` / `DT_DEBUG` / `link_map` | 不碰链接器状态 |
| hook `dl_iterate_phdr` | 由 `hide/phdr_hider.cpp` 对假模块隐藏、对框架模块换名（crc 自身不 hook 它） |
| 改写 `/proc/self/maps` 的 libc 行 | 不改 maps 视图（`map_files` 校验才看不出） |
| 扫描并改写所有 `svc #0` 指令 | 只给目标模块相关 `openat` 站点装 Dobby instrumentation |
| 用 `openat` 的 x1 把 maps 换成假文件 | x1 换的是“活内存镜像文件”，不是假 maps |
| 伪造一个 libc.so 文件 | 镜像内容 = 磁盘原样 + 各 PT_LOAD 活内存，大小 / 布局一致 |

## 索引（两个方向共用）

安装阶段按目标模块的**磁盘文件**建立 `〔运行期虚拟地址区间 → 文件偏移〕`
索引（`crc_image.cpp`）：每个 `PT_LOAD` 记下 `begin` / `end` / `file_offset` /
`file_size` / `writable`。**不 `mmap`**（整文件映射会以模块路径出现在
`/proc/self/maps` 里，被完整性检测当成“libc 被重复映射”），也**不保留常开
fd**（枚举 `/proc/self/fd` 的检测方会把“大小等于 libc 且以 ELF 头开头的 fd”
判成活内存镜像）：磁盘字节每次按需 `open` → `pread64` → `close`
（`read_image_bytes`）。

索引在运行期可以**追加**：`add_image_module()` 把一个新的 so 加进来。
为什么需要：`crc_svcbridge` 会往应用 so 的可执行段里写 Dobby 补丁，那些字节与
磁盘不一致；检测方只要把“自己的 so 磁盘内容”和“同一段活内存”比一次 CRC 就能
发现（`crc32Of(region.start)` 直接解引用，没有任何 syscall 可拦）。所以每插桩
一个 so，就把它注册进来，让它也有一份内容等于活内存的镜像。

表用**不可变快照 + 多缓冲轮换发布**：写者（`prepare_images` /
`add_image_module`）持 `g_table_mutex`，填好草稿后挑一块“非活动且读者计数为 0”
的缓冲区写完再切换活动下标（`publish_table`）。热路径（`touches_image` /
`sanitize_memory` / 视图过滤器）用 `TableRead` 护栏只做几次原子操作，不加锁、
不分配、不发系统调用。表放在 `.bss`，不动态分配——检测方会扫堆上的异常对象，
少一次分配少一处证据。

为什么是三块而不是两块：读者持护栏期间要跑 `pread64`，一个几十 MB 的模块可能
持续几十毫秒。双缓冲只有“活动”和“另一块”，写者等不到读者退出就只能二选一：
要么长时间阻塞在 hook 路径上，要么带着未归零的计数覆盖（读者读到写了一半的
表）。三块缓冲下写者总能挑到一块没人读的；实在都被占着就让本次发布失败
（`crc: no free index buffer, ...` 日志），索引保持原样，绝不让读者看到半张表。

因为活动表会被整体替换，任何**跨调用缓存**都必须拿拷贝：`copy_image_module()`、
`copy_image_module_path()`、`copy_image_ranges()`。`image_module_at()` 与
`image_ranges()` 返回的是内部指针，只在当前调用栈内有效；要对长期缓存做失效
判断，看 `image_generation()`（每次发布 +1）。

## 原理（磁盘 → 内存，主路径）

检测方可以完全不读自己的地址空间，而是用内联汇编 `svc #0` 把磁盘上的 libc.so
读出来，再和自己内存里的字节逐段算 CRC32、比对函数入口的前 16 字节。它读的是
**内核里的文件**，libc 层的 open/read hook 拦不到，因为 raw svc 根本不经过 libc。

所以 `crc_snapshot.cpp` 为每个被索引的模块生成一个**活内存镜像文件**：

1. 先整份写入磁盘文件（大小、ELF 头、程序头、节表都不变，检测方解析出的
   `diskPhdrs` 与真实文件一致）；
2. 再用当前进程内存覆盖**所有** `PT_LOAD` 区间——Dobby 写在函数入口的跳转、
   其它框架后加的补丁，都在这些区间里；
3. 可写段（`.got` / `.data` / RELRO）同样写活内存：从文件里读 GOT 的检测方看到
   的就是已经重定位过的指针（否则会读到磁盘上的旧值，看起来像“指向未映射地址”）；
   仍然按 `p_filesz` 截断，`.bss` 尾部不在文件里。

镜像的承载与发布：

* 首选应用私有目录下的普通文件（`$TMPDIR` / `$TMP` / `$TEMP` / `$HOME` 等按
  可写性逐个尝试；preload 早期环境变量还没被 `ActivityThread` 设上时，会从
  `/proc/self/maps` 里推出 `/data/data/<pkg>/cache`、`/files`、`/code_cache`）：
  先写 `<name>.tmp` 再 `renameat` 原子替换成固定文件名，路径字符串不变，读者
  要么看到旧文件（完整内容）、要么看到新文件；
* `memfd_create` 作为退路：内容填好后用 `dup3` 原子替换到**固定 fd** 上，对外
  路径恒为 `/proc/self/fd/<n>`；
* **为什么文件优先**：SELinux 给 memfd 的标签是 `appdomain_tmpfs`，`untrusted_app`
  通常不允许按路径 open 它（实测 `EACCES` + `avc: denied { open }`），也就是说
  memfd 建得出来、但检测方（以及任何按路径打开的代码）读不到。选路时会用裸
  `openat` 真的试开一次，打不开就换下一个后端；
* 命中时会重建内容（同一模块 250ms 内只重建一次，见 `kMinRefreshIntervalNs`），
  因此比 crc 更晚安装的 hook 也会被包含进镜像；检测方在循环里连续 open 同一模块
  时，也不会把进程拖进几十次全量拷贝；
* 启动时只建立容器（固定 fd / 固定路径 + 文件大小），内容留到第一次命中才填：
  `libart.so` 这类模块可能有几十 MB，没必要为“没人读”的模块白复制一份。

`crc_filehook.cpp` 负责把“对目标模块文件的只读打开”指向镜像，两条入口都覆盖：

* **raw svc 层**：应用 so 里的 `svc #0`（检测方常用内联汇编绕过 libc）由 syscall
  模块扫描、instrument；crc 注册 `__NR_openat` 观察者，在回调里把 `x1`（path
  指针）换成镜像路径。这条链路依赖 syscall 模块的加载监听能在 `dlopen` 返回时看到新
  库：判断调用者是否可信既不能用 `dladdr`（bionic 的 `dladdr` 只看调用者所在
  命名空间，`libnativeloader` / `libart` 里的 `android_dlopen_ext` 调用点常常解
  析不到），也不能要求调用者属于“有名字的模块”（实测这些调用点会落在 ART 的
  JIT code cache 等匿名可执行映射里）。现在的规则是：调用者必须是 `maps` 里真
  实存在、可读且可执行的指令地址，然后在它上面装返回点观察；前几次会把 caller
  的 `perm` / `path` 打印出来便于排查。返回点装不上时把路径放进兜底队列，等下
  一次加载的入口回调再扫；
  ⚠️ 上面这条链路依赖「syscall 模块把该 so 的 svc 站点装上」。**本版起 crc 不再
  依赖它**：`register_library_load_observer()` 让 crc 自己在 `dlopen` 返回点上同步
  `instrument_library()`，并且在那之后就 `sweep_anonymous_stubs()`。见下文
  「绕开匿名的 raw svc 跳板」；
* **libc 层**：`open` / `openat` / `open2` / `openat2` / `fopen` / `freopen` /
  `creat` 经 `io` 模块的 `OpenPathFilter`，在虚拟路径重定向之后再改写一次。

匹配规则：只处理“只读、不创建、不截断”的打开；先按完整路径精确比对，再按
`basename` 预筛后用 `fstatat` 的 `st_dev` / `st_ino` 认文件（覆盖
`/system/lib64/libc.so` 与 `/apex/.../libc.so` 互为符号链接的情况）。
`/proc/` 下的路径一律保持真实内容，唯一例外是
`/proc/<pid>/map_files/<start>-<end>`：它同样是“打开某个映射背后的文件”，
按 `st_dev` / `st_ino` 认出目标模块后也会被换成镜像（否则检测方用 map_files
读文件再和内存比 CRC 就能绕过本题）。

## fd 与路径的“身份”修正

内容对上了还不够。重定向之后这个 fd 的**内核身份**就是镜像文件，检测方不需要
读一个字节就能拆穿：

```text
stat("/apex/.../libc.so").st_size  = 真实大小
fstat(fd).st_size                  = 镜像大小（多了 4096 slack）
readlink("/proc/self/fd/<fd>")     = ".../.artwork/.art_cache_1234_0.bin"
```

任意一处对不上，“这个 fd 不是它自称的那个文件”就是结论。所以 `crc_viewhook.cpp`
在 `io` 模块新增的四个视图过滤器（`io/view_filter.{h,cpp}`）上注册：

| 通道 | 修正 |
| --- | --- |
| `fstat` / `fstatat(AT_EMPTY_PATH)` / `statx(AT_EMPTY_PATH)` | 归还**真实模块文件**的 stat（`st_dev` / `st_ino` / `st_size` 全对） |
| `readlink("/proc/self/fd/<fd>")` | 归还**真实模块路径** |
| `stat(镜像路径)` / `access(镜像路径)` | 同上（防御性：检测方自己拼路径来查） |
| `getdents64` | 镜像容器目录（`.artwork`）与镜像文件（`.art_cache_*`）不出现在枚举结果里 |

判定分两级，先廉价后昂贵：

1. **大小**：镜像容器大小恒为 `模块大小 + kImageSlackBytes`，一次整数比较就否掉
   绝大多数 fd，**一次系统调用都不发**。`fstat` 是进程里最高频的调用之一，这一级
   决定了代价上限；
2. **确认**：大小对上了才裸 `readlinkat("/proc/self/fd/<fd>")`（必须裸 syscall——
   libc 的 readlink 已被自己的视图过滤器改回模块路径了），用
   `module_index_for_image_path()` 从文件名里的下标反查模块。memfd 槽的 readlink
   结果带 ` (deleted)` 后缀，所以要认 `".bin (deleted)"`。

`getdents64` 这一条是唯一处理“存在性”的：前三条管的是“某个 fd/路径看起来是
什么”，但把应用目录整个递归枚举一遍、找“不属于这个应用的文件”完全不经过它们。
`filter_dirent_buffer()` 原地压缩内核写好的记录缓冲（记录布局与 raw svc 层的 gate
共用同一份实现，`io/view_filter.cpp`）。

压缩带来一个必须处理的边界：某一批可能全被隐藏，**返回 0 不等于 EOF**。内核在
返回前已经推进了目录偏移，再发一次就能拿到后面的条目；直接返回 0 会让应用自己的
目录少一截——副作用外泄比不隐藏更容易被发现。所以两处调用点（`hooked_getdents64`
与 gate 的 `__NR_getdents64` 分支）都是补读循环，`io::kDirentFilterRetries` 轮用尽
才当 EOF，绝不无限循环。读取文件名时也压在记录边界内（`d_reclen` 之后的填充字节
未必是 NUL），超长名字老实当成“不隐藏”，不为此上堆。

## 绕开匿名的 raw svc 跳板

检测方可以不经过应用 so 里的 `svc` 站点：自己 `mmap` 一页匿名内存，写入

```text
orr x8, xzr, x6    ; 0xAA0603E8
svc #0             ; 0xD4000001
ret                ; 0xD65F03C0
```

再 `mprotect(r-x)`，然后用函数指针调用这页。字节不在任何 so 的文本段里，
syscall 模块的 svc 扫描看不到。

`crc_svcbridge.cpp` 只在**它把跳板页改成可执行**的那次 `mprotect`（或
`pkey_mprotect`）上介入：`mprotect` 的 svc 站点在检测方自己的 so 里，回调里
核对页首 12 字节正好是上面三条指令后，把页首改写成
`ldr x16, #8 ; br x16 ; <gate 地址>`，于是它之后每一次“raw svc”都会先进入
`crc_syscall_gate`。

前提是那份检测 so 的 `mprotect` 站点本身被插桩了。这条前提由 crc 自己保证，
不依赖 syscall 模块的加载监听是否命中：

- **加载时同步插桩**（主路径）：`syscall_hook.h` 的
  `register_library_load_observer()` 在 `dlopen` 返回点所在线程上同步回调；
  `crc_svcbridge.cpp:on_library_loaded()` 在那时 `add_image_module()` +
  `scan_exec_ranges()`，把该 so 里 `mprotect` / `pkey_mprotect` / `openat` /
  `openat2` / `newfstatat` / `fstat` / `statx` 的 svc 站点装上，随后立刻
  `sweep_anonymous_stubs()` 补掉 constructor 里已经建好的跳板页。
- **巡检兜底**：`stub_watchdog_main()` 前 3 秒 5ms 一轮、30 秒内 20ms 一轮，
  扫到新库就立刻再巡检一次匿名可执行页。

⚠️ 两条路径都用 `syscall_scan.cpp:is_app_so_path()` 做筛选，它排除系统目录、
框架自己的虚拟化目录（`/virtual/cache/`、`/virtual/system/`、`/files/.shim/`）
与注入库。检测 so 的实际落点决定了这条链路成不成立：落在访客自己的
`/data/user/0/<pkg>/...`（或 `/data/data/<pkg>/...`）下就能命中；被放进
`/virtual/cache/` 一类框架目录就不会被插桩，此时只有「路径不确定」这一条限制
在起作用，不是时序问题。

gate 用同一套规则处理 `openat` / `openat2`（换成镜像文件），以及
`newfstatat(fd, "", AT_EMPTY_PATH)` / `fstat(fd, ...)` / `statx(dirfd, "",
AT_EMPTY_PATH, ...)`：用 `readlink("/proc/self/fd/N")` 反查 fd，认出镜像文件名
后把这次 stat 换成对**真实模块路径**的 `newfstatat`，于是 `st_dev` / `st_ino` /
`st_size` 与 `/proc/self/maps` 里那条映射完全自洽，“fd 身份 vs 路径身份 vs
maps inode”的自洽校验通过。

`openat` / `openat2` 还接受 `dirfd` 相对路径：先 `readlink("/proc/self/fd/<dirfd>")`
反查目录（去掉 ` (deleted)` 后缀）再拼成绝对路径，所以
`openat(dirfd_of_apex, "libc.so", O_RDONLY)` 同样命中。`AT_FDCWD` 的相对路径受
进程 cwd 影响、无法可靠解析，仍然不处理。

跳板改写同时挂在 `mprotect` 和 `pkey_mprotect` 上（两者只差第 4 个参数
`pkey`），检测方换哪一个都绕不过去。同一套处理也注册成 svc 观察者，覆盖跳板页
`mprotect` 失败、检测方退回“自己 so 里的内联 svc”的情况。

## 处理 dl_iterate_phdr 里的非系统模块

`hide/phdr_hider.cpp` hook `dl_iterate_phdr`（libc 的入口常常只是一条
`b __loader_dl_iterate_phdr`，装不下补丁时会直接 hook linker 实现，或从那条
`b` 解出目标地址）。对**外部回调**（`dladdr` 不在本库目录内）分两种处理：

* `libvat_native.so`：整条记录跳过。检测方在 constructor 里用
  `dl_iterate_phdr` 按这个 basename 找到自己，再对 PF_X 段做代码 CRC 基线；
  记录被藏掉后它一次也采样不到，自检直接返回，同时也不会出现在“非系统模块”里。
* 框架自己的模块（本库所在目录、`/virtual/cache/`、`/virtual/system/`、
  `/files/.shim/`，以及按 basename 认出的 `libvmcore` / `libvmpreload` /
  `libdobby` / `liblsplant` / `liblzma`）：只把 `dlpi_name` 换成
  `/apex/com.android.runtime/lib64/<name>`，`dlpi_addr` / `dlpi_phdr` 原样透传。
  检测方只看路径前缀，unwinder 仍然拿得到这条记录的映射信息。

框架自己的回调（`dladdr` 落在本库目录内，例如 syscall 模块的库扫描、lsplant
的 linker 定位）完全不过滤：否则这些模块在枚举自己时也会被自己的隐藏逻辑骗过去。

注意这跟"扫不扫访客 so"是两件事：`syscall_scan.cpp` 的
`is_framework_owned_directory`（`/virtual/cache/`、`/virtual/system/`、
`/files/.shim/`）依旧把框架目录排除在 svc 插桩之外，所以落在这些目录里的 so
不会被装观察点。

## 覆盖的读取入口

**这一节只对“镜像容器建不起来”的模块生效**（见开头“为什么不再双向对等”）：
容器就绪的模块，磁盘侧已经能输出活内存字节，内存侧再改写就是自相矛盾。

| 入口 | 做法 |
| --- | --- |
| `read(/proc/<pid>/mem)` | 复用 hide 模块的 `read` hook：在非 maps fd 透传完成后回调 sink，再用 `lseek` 的当前位置倒推地址 |
| `pread64` / `pread` | inline hook，地址就是 `offset` |
| `preadv` / `preadv64` | inline hook，按 iovec 顺序映射 |
| `readv` | inline hook，用当前位置倒推起始地址 |
| `process_vm_readv` | inline hook，仅 `pid == self`；按 local/remote iovec 对逐段替换 |
| `ptrace(PTRACE_PEEKDATA/PEEKTEXT)` | inline hook，仅 `pid == self`，改写 `*data` 里的那个字 |

`/proc/<pid>/mem` 的 fd 用裸 `readlinkat("/proc/self/fd/N")` 分类，命中
`/proc/self/mem`、`/proc/thread-self/mem`、`/proc/<本进程 pid>/mem`
（含 `/proc/<pid>/task/<tid>/mem`）。分类结果按 fd 缓存，在 `close` 时失效，
避免 fd 号复用导致误判；热路径上只有一次原子读，不做系统调用。

`touches_image()` 与 `sanitize_memory()` 共用同一个判据（`image_container_active`），
所以容器就绪时 `crc_memread` 连 `readlinkat` 都不会发。读取失败时**保持原字节**
而不是清零——清零是自证：真实进程里这段内存不可能整片是 0。

## 覆盖的“读磁盘”入口

| 入口 | 做法 |
| --- | --- |
| 应用 so 里的 raw `svc #0` openat | syscall 模块扫描 + Dobby instrumentation，crc 观察者改写 `x1` |
| `open` / `openat` / `open2` / `openat2` | io 模块的 open 过滤器改写最终路径 |
| raw `openat` / `openat2` / `newfstatat` / `fstat` / `statx` 的 svc | `crc_svcbridge`：直连 svc 走观察者；匿名可执行页跳板（`mprotect` / `pkey_mprotect` 成 r-x 时）改接到 gate；`AT_EMPTY_PATH` 的 fd stat 换成真实模块路径 |
| raw `getdents64` 的 svc | gate 里补读循环 + `io::filter_dirent_buffer`，藏掉镜像容器目录与文件 |
| `fstat` / `fstatat(AT_EMPTY_PATH)` / `statx(AT_EMPTY_PATH)`（libc 层） | io 新增的 `hooked_fstat` + 视图过滤器，把镜像 fd 的身份换回真实模块 |
| `readlink("/proc/self/fd/N")` | io 的 readlink 家族统一过视图过滤器，归还真实模块路径 |
| `openat` 的 `dirfd` 相对路径 | 先 `readlink("/proc/self/fd/<dirfd>")` 反查目录拼绝对路径（`AT_FDCWD` 除外） |
| `fopen` / `freopen` / `creat` | 同上（`fopen` 的 mode 换算成等价 open 标志） |
| `openat` 的符号链接 / 同文件不同路径 | 按 `st_dev` + `st_ino` 识别后同样重定向 |
| `/proc/<pid>/map_files/<a>-<b>` 的打开 | 同样是“打开某条映射背后的文件”，按 `st_dev` + `st_ino` 识别后重定向（其余 `/proc` 路径保持真实内容） |

## 环境变量

| 变量 | 默认值 | 含义 |
| --- | --- | --- |
| `BOX_CRC_DISABLE` | 未设置 | `1` 关闭整个模块 |
| `BOX_CRC_MODULES` | `libc.so,libart.so` | 逗号分隔的模块 basename / 完整路径；`all` / `*` 表示所有已加载模块 |
| `BOX_CRC_FILE_REDIRECT` | 未设置 | `0` 只关闭“磁盘侧”重定向（含视图修正），保留内存自读还原 |

## 已知不覆盖

* 在 crc 安装**之前**就完成的读取（与其它 preload 模块相同的时序约束）；
* 安装之后才 `dlopen` 进来的模块：`prepare_images()` 只在启动时跑一次，之后的
  索引靠 `add_image_module()` 扩展。本版有两条扩展路径：巡检线程（每轮解析 maps）
  与**加载时同步路径**（`syscall_hook` 的 `register_library_load_observer` →
  `crc_svcbridge.cpp:on_library_loaded`，在 `dlopen` 返回点所在线程上直接
  `instrument_library()`）。两者都只处理 `is_app_so_path()` 的库 —— 一个“安装后
  才 dlopen、且不在应用目录下”的模块，对它的 `open` 仍然会打开真实文件。
  默认白名单里的 libc/libart 是启动期就加载的，不受影响
  （`BOX_CRC_MODULES=all` 也只覆盖当时已加载的模块）；
* **（本版已收窄）** 检测方如果在 so 的 constructor 里**立刻**做检查，仍然可能抢在
  前面。Android 的 linker 是在 `dlopen` 内部跑 `DT_INIT` / `DT_INIT_ARRAY` 的，而
  crc 的同步插桩挂在 `dlopen` 返回点（`on_library_loaded`）上 —— 那时 constructor
  已经执行过了。因此：
  - 检测方在 constructor 里建匿名跳板 → 建页那次 `mprotect` 抢不到，但紧接着
    `on_library_loaded` 里的 `sweep_anonymous_stubs()` 会**立刻**把已存在的跳板页
    改写成 gate（不是预防，是补救；只要它的第一次 raw svc 还没发出去就有效）。
    它若在 constructor 里就发 `openat2` 读 libc.so，这一次仍会漏。
  - 检测方在 constructor 里**同时**建跳板并发起读取 → 属于上面的漏网情况；
  - 检测入口在 Java 侧（`System.loadLibrary` 之后调 JNI 方法，样例就是如此）→
    `on_library_loaded` 与那次 Java 调用之间隔着 JNI 注册与类初始化，站点足够装好，
    不受影响。
  这也说明为什么「加载时同步插桩」比原来的纯轮询强：轮询连 constructor 之后那几十
  毫秒都经常错过，同步点则一定在调用方使用该库之前；
* `mmap(/proc/self/mem)` 之后直接读映射、`splice`、`io_uring` 等非常规读取路径；
* 写入（`PTRACE_POKEDATA`、`process_vm_writev`、对 `/proc/self/mem` 的 `write`）
  不做处理：检测方写内存会真的写进去，本模块只负责“读出来看起来是原样”；
* 直接读自己地址空间（`memcpy`、自己解引用 `region.start` 算 CRC）无法拦截——
  这正是现在以磁盘侧为主路径的原因：内存里的事实是 P，就让磁盘侧也输出 P
  （见开头“为什么不再双向对等”）；
* `AT_FDCWD` 的相对路径（进程 cwd 一旦被检测方 `chdir` 过就无法可靠解析）；
* libc `syscall(__NR_openat, ...)` 包装不覆盖（变参无法安全转发）；
* 镜像仍然是一个真实文件（`<cache>/.artwork/.art_cache_<pid>_<idx>.bin`）。它
  不在 maps 里、不在 fd 表里常开，`getdents64` 也已经把容器目录与文件名从枚举
  结果里拿掉，但用 `openat` + `getdents` 之外的路径（比如自己拼出候选文件名逐个
  `stat`）仍然可能撞上；退化成 memfd 时 fd 表里会留一个 `/proc/self/fd/<n>`；
* `getdents64` 的隐藏只作用于**按目录项枚举**。`readdir` 之外的实现（自己用
  `openat` + 已知文件名逐次试探）不经过它。

## 诊断日志

`prepare_images()` 结束时会往 logcat 打两组 `crc:` 日志，用来解释“检测方仍然报
libc 被重复映射 / CRC 不一致”这类问题：

```text
crc: maps libc.so [0x7670efc000-0x7670efd000] off=0x0 perm=--xp path=/apex/.../libc.so
crc: module libc.so: maps entries=5, indexed ranges=4, maps base=0x734062f000, phdr base=0x734062f000
```

* `crc: maps ...`：maps 里**每一条** basename 等于目标模块（忽略 ` (deleted)`）的
  映射，带地址、文件偏移、权限和完整路径。同一个模块出现多条 `off=0x0` 的映射，
  检测方就会报“重复加载”；出现 `--xp` 且地址不在主映射里的条目，就是“另一份按
  文件映射进来的代码副本”，它里面的字节是磁盘原样，镜像无法同时匹配它和主副本。
* `crc: module ...`：本模块索引到的区间数、maps 里的首地址与 `dl_iterate_phdr`
  报告的 load bias；两者不一致时检测方会报“基址与 maps 不一致”。

安装与命中阶段还有几类日志，用来判断“检测方到底读到的是镜像还是真实文件”：

```text
crc: file redirect installed (2 module image file(s), raw svc=on, fd view=on)
crc: fd view filters installed (fstat, statx, readlink, getdents64)
crc: svc bridge installed (mprotect=on openat2=on openat=on newfstatat=on fstat=on statx=on pkey_mprotect=on)
crc: anonymous syscall stub at 0x7f... redirected to gate
crc: self-test open(/apex/.../libc.so) -> fd=95 kernel=/data/.../.artwork/.art_cache_13021_0.bin view=/apex/.../libc.so fstat_size=2015432
crc: image verify for libc.so: 4 range(s) sampled, 0 mismatched
crc: raw openat(/apex/.../libc.so) -> /data/.../.artwork/.art_cache_13021_0.bin
crc: mirroring /data/app/.../libmod.so (3 PT_LOAD range(s), 3 module(s) total)
```

* `self-test open`：安装时同时看三样东西——`kernel` 是裸 syscall 拿到的链接目标
  （镜像文件），`view` 是 libc `readlink` 拿到的（应当是真实模块路径），
  `fstat_size` 是 libc `fstat` 的结果（应当是真实模块大小）。后两者没有还原成
  真实身份，就说明视图过滤器没接上；
* `fd view filters installed`：视图层装上了。这行不出现而 `file redirect` 出现了，
  说明 `image_module_count()==0`（模块没索引到），视图层无处可依；
* `image verify`：刷新后抽查每个区间的前 16 字节是否等于当前内存，`mismatched`
  应为 0；不为 0 说明镜像本身没填对；
* `mirroring ...`：运行期追加了一个模块（`add_image_module`），它现在也有镜像了；
* `raw openat ... -> ...` / `open ... -> ...`：真正的重定向命中日志（各前 8 次）。
  检测方做校验时这几条一条都没有，就说明它打开的是真实文件。

如果命中日志一条都没有，先看 syscall 扫描这一侧：

```text
syscall hook: android_dlopen_ext(.../libvat_native.so): caller 0x... perm=r-xp path=<anonymous>
syscall hook: instrumented loader return site 0x...
```

第一条把调用点的权限和路径打出来（前 4 次）。`path=<anonymous>` 说明调用点落在
JIT code cache、注入器跳板这类匿名可执行页里，这是正常的——返回点补丁只要地址
可执行就能装。第二条不出现则说明该加载没有被观察到，应用 so 的 `svc #0` 也就不会
被 instrument，检测方一定会读到真实文件。

## 集成点

* `CMakeLists.txt`：`BOX_CRC_SOURCES` 加入 `vmpreload`（`crc_image`、
  `crc_snapshot`、`crc_filehook`、`crc_memread`、`crc_viewhook`、`crc_svcbridge`、
  `crc_init`）；
* `preload.cpp`：注册 `crc`，优先级 `400`（在 hide / io / syscall 之后）；
* `hide/map_hider.h`：新增 `set_read_sink` / `set_fd_close_sink` /
  `has_map_read_hook` / `has_fd_close_hook`，让 crc 复用已有的 `read`、`close`
  inline hook（Dobby 不允许同一地址装两次 hook）；
* `io/open_filter.h`：新增 open 专用路径过滤器（`apply_redirect` 被 stat /
  access / xattr 等共用，不能直接在里面加“换文件”逻辑）；
* `io/view_filter.h`：新增 fd / 路径 / 目录项三态视图过滤器，签名见
  `FdStatFilter` / `FdStatxFilter` / `PathViewFilter` / `DirentHideFilter`。
  它只服务 crc，但放在 `io` 层是因为改动点都在 io 的 hook 里（stat 家族、
  readlink 家族、getdents64）；
* `io/hooks_stat.cpp`：新增 `hooked_fstat`（io 全表原本没有它），并把
  `fstatat` / `statx` 的 `AT_EMPTY_PATH` 分支接上视图过滤器；
* `io/hooks_dir.cpp`：新增 `hooked_getdents64`（`force_inline=true`——libc 的
  `readdir` 直接调它，PLT 腿盖不到）；
* `syscall/syscall_hook.h`：新增 `register_svc_observer`，让 crc 复用 syscall
  模块的 so 扫描与 `svc` instrumentation，不必自己再扫一遍；观察者表容量
  提到 16（open 日志 3 + crc 7 + 余量）；
* `crc/crc_svcbridge.{h,cpp}`：新增，见上；
* `crc/crc_viewhook.{h,cpp}`：新增，见“fd 与路径的身份修正”；
* `hide/phdr_hider.{h,cpp}`：新增，`hide_init` 在解析出本库目录后立即安装。
