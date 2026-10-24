# crc —— libc CRC 绕过

检测方（加固 / 反作弊 / 完整性校验）最常见的做法是：

1. 从 `/proc/self/maps` 找到目标模块（libc.so、libart.so）的基址；
2. 通过 `/proc/self/mem`（或 `process_vm_readv`、`ptrace`）把模块的只读段读出来；
3. 与磁盘上的原始文件逐字节比较 / 算 CRC。

只用第 2 步时，检测方读到的就是真实内存，任何 hook 都藏不住。所以本模块做两个
方向的事情：

* **内存 → 磁盘**：拦住进程内自读，把读到的只读段还原成磁盘字节
  （`crc_image.cpp` / `crc_memread.cpp`）；
* **磁盘 → 内存**：拦住对目标模块文件的只读打开，把它重定向到一份“按当前活内存
  生成的文件”，让检测方读到的磁盘内容与内存一致（`crc_snapshot.cpp` /
  `crc_filehook.cpp`）。

两个方向合起来，检测方无论从哪一侧取字节，看到的都是同一份内容。

## 与旧实现的区别

旧实现（`shadow libc` 那一套）会重构一份影子映射，并改写 `link_map`、`DT_DEBUG`、
`dl_iterate_phdr`、`dladdr`、`getauxval`、`/proc/self/maps` 的输出。这些都在动
**进程的全局视图**，任何一处不一致都会让 ART / 动态链接器 / 崩溃展开器走到错误
分支，直接崩溃。本模块完全不碰这些：

| 旧实现 | 本实现 |
| --- | --- |
| 复制 libc 代码段到影子映射 | 不映射、不执行影子代码 |
| 改写 `r_debug` / `DT_DEBUG` / `link_map` | 不碰链接器状态 |
| hook `dl_iterate_phdr` / `dladdr` / `getauxval` | 不 hook 这些符号 |
| 改写 `/proc/self/maps` 的 libc 行 | 不改 maps 视图（`map_files` 校验才看不出） |
| 扫描并改写所有 `svc #0` 指令 | 只给目标模块相关 `openat` 站点装 Dobby instrumentation |
| 用 `openat` 的 x1 把 maps 换成假文件 | x1 换的是“活内存镜像文件”，不是假 maps |
| 伪造一个 libc.so 文件 | 镜像内容 = 磁盘原样 + 各 PT_LOAD 活内存，大小 / 布局一致 |

## 原理（内存 → 磁盘）

安装阶段把目标模块的**磁盘文件**以只读 fd 打开（**不** `mmap`：整文件映射会以
模块路径出现在 `/proc/self/maps` 里，被完整性检测当成“libc 被重复映射”），
为每个 `PT_LOAD` 建立 `〔运行期虚拟地址区间 → 文件偏移〕` 索引
（`crc_image.cpp`）；磁盘字节按需 `pread64`（`read_image_bytes`）。

之后对进程内自读做拦截，在缓冲区返回给调用方**之前**，把落在这些区间里的字节
替换成磁盘文件里的原始字节（`crc_image.cpp: sanitize_memory`）：

* 只读段（`r--p` / `r-xp`）在正常运行中与磁盘一致（libc 是 PIC，不需要文本重定位），
  “磁盘字节”就是“没有被 hook 时的内存字节”；
* 可写段（`rw-p`，含 `.got` / `.data`）运行期本来就和磁盘不同，**不参与替换**，
  避免把合法的重定位结果改成错误值（这些段仍进索引，供镜像文件覆盖用）；
* `p_memsz > p_filesz` 的尾部（`.bss`）按 0 处理。

因为只是“把读到的内容还原”，进程里任何真实映射、权限、链接结构都没有被修改，
不存在旧方案那类全局不一致导致的崩溃。

## 原理（磁盘 → 内存）

光还原内存不够：检测方可以完全不读自己的地址空间，而是用内联汇编 `svc #0`
把磁盘上的 libc.so 读出来，再和自己内存里的字节逐段算 CRC32、比对函数入口的前
16 字节。它读的是**内核里的文件**，libc 层的 open/read hook 拦不到，因为 raw svc
根本不经过 libc。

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
* 每次命中都会重建内容，因此比 crc 更晚安装的 hook 也会被包含进镜像；
* 启动时只建立容器（固定 fd / 固定路径 + 文件大小），内容留到第一次命中才填：
  `libart.so` 这类模块可能有几十 MB，没必要为“没人读”的模块白复制一份。

`crc_filehook.cpp` 负责把“对目标模块文件的只读打开”指向镜像，两条入口都覆盖：

* **raw svc 层**：应用 so 里的 `svc #0`（检测方常用内联汇编绕过 libc）由 syscall
  模块扫描、instrument；crc 注册 `__NR_openat` 观察者，在回调里把 `x1`（path
  指针）换成镜像路径。这条链路依赖 `loader_watch` 能在 `dlopen` 返回时看到新
  库：判断调用者是否可信既不能用 `dladdr`（bionic 的 `dladdr` 只看调用者所在
  命名空间，`libnativeloader` / `libart` 里的 `android_dlopen_ext` 调用点常常解
  析不到），也不能要求调用者属于“有名字的模块”（实测这些调用点会落在 ART 的
  JIT code cache 等匿名可执行映射里）。现在的规则是：调用者必须是 `maps` 里真
  实存在、可读且可执行的指令地址，然后在它上面装返回点观察；前几次会把 caller
  的 `perm` / `path` 打印出来便于排查。返回点装不上时把路径放进兜底队列，等下
  一次加载的入口回调再扫；
* **libc 层**：`open` / `openat` / `open2` / `openat2` / `fopen` / `freopen` /
  `creat` 经 `io` 模块的 `OpenPathFilter`，在虚拟路径重定向之后再改写一次。

匹配规则：只处理“只读、不创建、不截断”的打开；先按完整路径精确比对，再按
`basename` 预筛后用 `fstatat` 的 `st_dev` / `st_ino` 认文件（覆盖
`/system/lib64/libc.so` 与 `/apex/.../libc.so` 互为符号链接的情况）。
`/proc/` 下的路径一律保持真实内容，唯一例外是
`/proc/<pid>/map_files/<start>-<end>`：它同样是“打开某个映射背后的文件”，
按 `st_dev` / `st_ino` 认出目标模块后也会被换成镜像（否则检测方用 map_files
读文件再和内存比 CRC 就能绕过本题）。

## 覆盖的读取入口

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

## 覆盖的“读磁盘”入口

| 入口 | 做法 |
| --- | --- |
| 应用 so 里的 raw `svc #0` openat | syscall 模块扫描 + Dobby instrumentation，crc 观察者改写 `x1` |
| `open` / `openat` / `open2` / `openat2` | io 模块的 open 过滤器改写最终路径 |
| `fopen` / `freopen` / `creat` | 同上（`fopen` 的 mode 换算成等价 open 标志） |
| `openat` 的符号链接 / 同文件不同路径 | 按 `st_dev` + `st_ino` 识别后同样重定向 |
| `/proc/<pid>/map_files/<a>-<b>` 的打开 | 同样是“打开某条映射背后的文件”，按 `st_dev` + `st_ino` 识别后重定向（其余 `/proc` 路径保持真实内容） |

## 环境变量

| 变量 | 默认值 | 含义 |
| --- | --- | --- |
| `BOX_CRC_DISABLE` | 未设置 | `1` 关闭整个模块 |
| `BOX_CRC_MODULES` | `libc.so,libart.so` | 逗号分隔的模块 basename / 完整路径；`all` / `*` 表示所有已加载模块 |
| `BOX_CRC_FILE_REDIRECT` | 未设置 | `0` 只关闭“磁盘侧”重定向，保留内存自读还原 |

## 已知不覆盖

* 在 crc 安装**之前**就完成的读取（与其它 preload 模块相同的时序约束）；
* 安装之后才 `dlopen` 进来的模块不会进入镜像索引：`prepare_images()` 只在启动时
  跑一次，之后的索引不会扩展，对它们的 `open` 仍然打开真实文件。默认白名单里的
  libc/libart 是启动期就加载的，不受影响（`BOX_CRC_MODULES=all` 也只覆盖当时已
  加载的模块）；
* 检测方如果在 `JNI_OnLoad` / so 的 constructor 里**立刻**做检查，libc 层
  （`open`/`openat`/`fopen`）已经被过滤器覆盖，但 raw svc 层可能还没准备好：
  应用 so 的 `svc` 扫描发生在 `dlopen` 返回之后的 loader_watch 回调里，那一刻
  刚加载的 so 里的 `openat` 站点尚未被 instrumentation。把检查放到
  `System.loadLibrary` 返回之后（样例就是如此）不受影响；
* `mmap(/proc/self/mem)` 之后直接读映射、`splice`、`io_uring` 等非常规读取路径；
* 写入（`PTRACE_POKEDATA`、`process_vm_writev`、对 `/proc/self/mem` 的 `write`）
  不做处理：检测方写内存会真的写进去，本模块只负责“读出来看起来是原样”；
* 直接读自己地址空间（`memcpy`）无法拦截——所以磁盘侧也要一起改（见上），
  两边内容一致后这种比较自然通过；
* 镜像文件与真实文件的 `inode` / `st_dev` 不同：如果检测方 `fstat` 它打开的 fd
  再和 maps 里的文件比对身份，会发现不一致。样例检测只比内容，不受影响；
* 镜像有可观察的痕迹：临时文件模式会在应用私有目录里留一个
  `.box_crc_<pid>_<idx>.img`（`$TMPDIR` 下）；退化成 memfd 时进程 fd 表里还会留
  一个常开的 `/proc/self/fd/<n>`（`memfd:box-crc-image`）。扫目录 / 枚举 fd 的
  检测方能看到它们；
* `openat2` 的 raw svc 版本不覆盖（只覆盖 libc `openat2`）；
* 相对路径 + dirfd 的 raw `openat` 不覆盖（只处理绝对路径）；
* libc `syscall(__NR_openat, ...)` 包装不覆盖（变参无法安全转发）；
* 给应用 so 的 `svc` 站点装 instrumentation 会改变它自己的代码字节：如果检测方
  对**自己所在的 so** 做代码 CRC，会看到自己的 `openat` 站点被改过。样例只校验
  libc / libart，不受影响。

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
crc: file redirect installed (2 module image file(s), raw svc=on)
crc: self-test open(/apex/.../libc.so) -> fd=95 target=/data/.../.box_crc_13021_0.img
crc: image verify for libc.so: 4 range(s) sampled, 0 mismatched
crc: raw openat(/apex/.../libc.so) -> /data/.../.box_crc_13021_0.img
```

* `self-test open`：安装时用 libc 的 `open` 打开目标模块，看 `target` 是不是镜像
  文件；不是就说明 libc 层过滤器没生效（或容器没建起来）；
* `image verify`：刷新后抽查每个区间的前 16 字节是否等于当前内存，`mismatched`
  应为 0；不为 0 说明镜像本身没填对；
* `raw openat ... -> ...` / `open ... -> ...`：真正的重定向命中日志（各前 8 次）。
  检测方做校验时这三条一条都没有，就说明它打开的是真实文件。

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
  `crc_snapshot`、`crc_filehook`、`crc_memread`、`crc_init`）；
* `preload.cpp`：注册 `crc`，优先级 `400`（在 hide / io / syscall 之后）；
* `hide/map_hider.h`：新增 `set_read_sink` / `set_fd_close_sink` /
  `has_map_read_hook` / `has_fd_close_hook`，让 crc 复用已有的 `read`、`close`
  inline hook（Dobby 不允许同一地址装两次 hook）；
* `io/open_filter.h`：新增 open 专用路径过滤器（`apply_redirect` 被 stat /
  access / xattr 等共用，不能直接在里面加“换文件”逻辑）；
* `syscall/syscall_hook.h`：新增 `register_svc_observer`，让 crc 复用 syscall
  模块的 so 扫描与 `svc` instrumentation，不必自己再扫一遍。
