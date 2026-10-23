# crc —— libc CRC 绕过

检测方（加固 / 反作弊 / 完整性校验）最常见的做法是：

1. 从 `/proc/self/maps` 找到目标模块（libc.so、libart.so）的基址；
2. 通过 `/proc/self/mem`（或 `process_vm_readv`、`ptrace`）把模块的只读段读出来；
3. 与磁盘上的原始文件逐字节比较 / 算 CRC。

检测方拿不到“真实内存”时，CRC 就永远不会命中被打过 hook 的字节。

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
| 改写 `/proc/self/maps` 的 libc 行 | 不改 maps 视图 |
| 扫描并改写所有 `svc #0` 指令 | 不修改任何代码 |
| 用 `openat` 的 x1 把 maps 换成假文件 | 不需要伪造文件 |

## 原理

安装阶段把目标模块的**磁盘文件**以 `mmap(PROT_READ, MAP_PRIVATE)` 映射进来，
为每个“可读且不可写”的 `PT_LOAD` 建立
`〔运行期虚拟地址区间 → 文件偏移〕` 索引（`crc_image.cpp`）。

之后对进程内自读做拦截，在缓冲区返回给调用方**之前**，把落在这些区间里的字节
替换成磁盘文件里的原始字节（`crc_image.cpp: sanitize_memory`）：

* 只读段（`r--p` / `r-xp`）在正常运行中与磁盘一致（libc 是 PIC，不需要文本重定位），
  “磁盘字节”就是“没有被 hook 时的内存字节”；
* 可写段（`rw-p`，含 `.got` / `.data`）运行期本来就和磁盘不同，**不参与替换**，
  避免把合法的重定位结果改成错误值；
* `p_memsz > p_filesz` 的尾部（`.bss`）按 0 处理。

因为只是“把读到的内容还原”，进程里任何真实映射、权限、链接结构都没有被修改，
不存在旧方案那类全局不一致导致的崩溃。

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

## 环境变量

| 变量 | 默认值 | 含义 |
| --- | --- | --- |
| `BOX_CRC_DISABLE` | 未设置 | `1` 关闭整个模块 |
| `BOX_CRC_MODULES` | `libc.so,libart.so` | 逗号分隔的模块 basename / 完整路径；`all` / `*` 表示所有已加载模块 |

## 已知不覆盖

* 在 crc 安装**之前**就完成的读取（与其它 preload 模块相同的时序约束）；
* 安装之后才 `dlopen` 进来的模块——`dlopen` / `android_dlopen_ext` 已经被 syscall
  模块 hook，无法再挂监听，因此索引不会更新。默认白名单里的 libc/libart 都是
  启动期就存在的，不受影响；需要覆盖时请用 `BOX_CRC_MODULES=all` 并在启动早期安装；
* `mmap(/proc/self/mem)` 之后直接读映射、`splice`、`io_uring` 等非常规读取路径；
* 写入（`PTRACE_POKEDATA`、`process_vm_writev`、对 `/proc/self/mem` 的 `write`）
  不做处理：检测方写内存会真的写进去，本模块只负责“读出来看起来是原样”；
* 直接读自己地址空间（`memcpy`）无法拦截——但这种方式读到的本来就是真实内存，
  检测方无法据此区分“被 hook”与“未 hook”，不属于绕过范围。

## 集成点

* `CMakeLists.txt`：`BOX_CRC_SOURCES` 加入 `vmpreload`；
* `preload.cpp`：注册 `crc`，优先级 `400`（在 hide / io / syscall 之后）；
* `hide/map_hider.h`：新增 `set_read_sink` / `set_fd_close_sink` /
  `has_map_read_hook` / `has_fd_close_hook`，让 crc 复用已有的 `read`、`close`
  inline hook（Dobby 不允许同一地址装两次 hook）。
