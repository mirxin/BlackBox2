# C 重写规范（jni/）

本目录已从 C++20 全面改为 C11（`_GNU_SOURCE`）+ POSIX。除下列 4 个第三方 C++ ABI 桥接
TU 外，任何 `.c` / `.h` 不得出现 C++ 语法：

```
hook/lsplt_bridge.cpp              lsplt.hpp 是 C++ 接口
lsplant/lsplant-bridge.cpp         lsplant.hpp 是 C++ 库
lsplant/lsplant-helper.cpp         lsplant::InitInfo 的 resolver 签名固定为 std::string_view
lsplant/lsplant-unhook-guard.cpp   lsplant 的生命周期守卫，同样直接对 lsplant.hpp 编程
```

后三个共同构成 lsplant 桥接层，对外只经 `lsplant/lsplant_bridge.h` 暴露 `box_lsplant_*`。

## 1. 语言与工具链

- `-std=c11`，`_GNU_SOURCE`，Android NDK r26+ clang，bionic。
- 允许：`stdbool.h`、`stdatomic.h`、`_Atomic`、`static inline`、`_Thread_local`、
  `typeof`（GCC 扩展，仅限内部实现）、`__attribute__`。
- 禁止：`namespace`、`class`、`template`、`new` / `delete`、异常、`auto`、
  `nullptr`（用 `NULL`）、引用参数、函数重载、成员函数、`std::` 任何东西。
- `.c` 里的整型字面量转换一律显式 `(type)` 强转，不用 `static_cast`。
- 结构体零初始化用 `= {0}`；C++ 的 `{}` 默认成员初始化全部移除，初始化由
  `*_init()` 函数或 `{0}` 完成。

## 2. 四个 C++ 桥接 TU（唯一例外）

```
hook/lsplt_bridge.cpp               -> lsplt::MapInfo::Scan / RegisterHook / CommitHook
lsplant/lsplant-bridge.cpp          -> lsplant::v2::Init / Hook / UnHook / IsHooked（JNI 入口）
lsplant/lsplant-helper.cpp          -> box_lsplant_init / 加载与 elf 缓存 / xz 解压
lsplant/lsplant-unhook-guard.cpp    -> 进程退出时批量 UnHook
```

- 四个文件只做「C 结构体 <-> C++ 类型」的转换与第三方调用，不含业务逻辑；逻辑全部在 `.c`。
- 对 C 侧只暴露 `extern "C"` 的 `box_*` 函数，声明放 `hook/lsplt_bridge.h`、
  `lsplant/lsplant_bridge.h`（这两个头也必须能被 C 编译，内部用
  `#ifdef __cplusplus` 包住 C++ 部分）。
- `hook/lsplt_bridge.cpp` 单独编成 STATIC 小库 `box_lsplt_bridge` 再链进 vmpreload，这样
  vmpreload 的 C 侧保持纯 C 语义；lsplant 的三个直接编进 vmcore（vmcore 本就要链
  `lsplant::lsplant`，抽库无收益）。
- 任何桥接 TU 都不进 `target_precompile_headers`，避免 C PCH 被 C++ TU 复用。

## 3. 标识符

| 种类 | 规则 | 例 |
| --- | --- | --- |
| 公共函数 | `box_<模块>_<动词_宾语>(...)` | `box_config_publish()` |
| 模块内部函数 | 同上 + `static` | `static bool parse_entry(...)` |
| 类型 | `box_<模块>_<名词>_t`（`typedef struct`） | `box_link_client_info_t` |
| 不透明类型 | `typedef struct box_x box_x_t;` | `box_link_shm_region_t` |
| 枚举值 | `BOX_<模块>_<组>_<值>` | `BOX_HOOK_INLINE_DOBBY` |
| 编译期常量 | `BOX_<模块>_<名>` 宏 | `BOX_LINK_MAX_PAYLOAD` |
| 文件级全局 | `g_` + snake_case | `g_hidden_names` |
| 结构体字段 | snake_case（原 camelCase 全改） | `parent_vpid` |
| 被 hook 的 libc 函数实现 | `hooked_<同名>`（保持符号语义） | `hooked_openat` |

改名是机械的：`Module::method_name` -> `box_<module>_method_name`；
`Hook::Installer::hook` -> `box_hook_installer_hook`；
`Link::Wire::Writer::i32` -> `box_wire_write_i32`。

模块前缀表（固定，不得自创）：

```
config  box_config_*     hook    box_hook_*      io     box_io_*
exec    box_exec_*       hide    box_hide_*      syscall box_syscall_*
crc     box_crc_*        link    box_link_*      preload box_preload_*
lsplant box_lsplant_*    common  box_util_* / box_buf_* / box_strset_* / sys_*
```

## 4. 容器替代

| C++ | C |
| --- | --- |
| `std::string`（路径、定长文本） | `char buf[PATH_MAX]` + `size_t` 长度 |
| `std::string`（可增长） | `box_buf_t` + `box_buf_append_*`，或 `char[固定上限]` |
| `std::vector<uint8_t>` | `box_buf_t`（`common/containers.h`） |
| `std::vector<std::string>`（名单） | `box_name_list_t`（定长二维数组，上限即线格式上限） |
| `std::vector<T>`（其它） | `box_<t>_list_t { T *items; size_t count, capacity; }` + `_push` / `_free` |
| `std::unordered_set<std::string>` | `box_strset_t`（开放寻址，`common/containers.h`） |
| `std::mutex` | `pthread_mutex_t` + `pthread_mutex_lock/unlock`；`std::lock_guard` 用 `goto` 成对释放或 `box_mutex_guard_t` |
| `std::condition_variable` | `pthread_cond_t`（`pthread_condattr_setclock(CLOCK_MONOTONIC)`）+ 循环重判谓词 |
| `std::thread` | `pthread_create` + `pthread_detach` |
| `std::atomic<T>` | `_Atomic T` / `_Atomic(T)` + `atomic_load_explicit` 等；`std::memory_order_*` -> `memory_order_*` |
| `try/catch` | 删除；C 里没有异常来源 |
| `std::function` | 函数指针 |
| lambda | 函数指针 + `void *context` |

- 需要「锁 + 提前返回」的地方允许 `goto done;`，但一个函数只用一个出口标签。
- 新分配的内存必须 `free`；故意泄漏（跨 fork 快照、永不析构的注册表）要在注释里
  写清理由，与旧实现一致。

## 5. 头文件

- 全部加 include guard `BOX_<PATH>_H`；公共头加
  `#ifdef __cplusplus extern "C" { #endif` 包裹（供桥接 TU 与宿主
  `libbmlink.so` 的 C++ TU 使用）。
- 头只放声明与 `static inline`；不放可变全局定义（用 `extern`）。
- include 依赖保持单向，与旧实现的 include 图一致。

## 6. 模块入口约定

每个参与 preload 的模块必须暴露：

```c
void box_<module>_preload_init(void);
```

由 `preload.c` 的 `box_preload_register_builtin_modules()` 注册，优先级与旧实现一致：
link=0、hide=100、io=200、syscall=300、crc=400。

## 7. JNI 与导出符号（不得改名）

`vmcore.c` 内导出符号逐字符保持不变（Java 侧按名字绑定）：

```
JNI_OnLoad
Java_xin_micro_blackbox_client_VMCore_native_1initPreload
Java_xin_micro_blackbox_client_VMCore_native_1initIoRedirect
Java_xin_micro_blackbox_client_VMCore_native_1fakeBuild
Java_xin_micro_blackbox_client_VMCore_native_1setVpid
Java_xin_micro_blackbox_lsplant_LSPlantHook_native_1hookMethod
Java_xin_micro_blackbox_lsplant_LSPlantHook_native_1unhookMethod
Java_xin_micro_blackbox_lsplant_LSPlantHook_native_1isHooked
InitLsplant
```

其余 `extern "C"`（`vm_preload_init` 构造函数、`BinarySyscallFinder` 的 5 个函数、
`crc_syscall_gate`）保留原符号名，因为它们是 ABI（Dobby 跳板里写死了地址/名字）。

## 8. 并发

- 原子量只用于跨线程可见性，不用于替代锁；发布快照的写法保持「整份填好再
  release 换指针」。
- `pthread_mutex_t` 一律 `PTHREAD_MUTEX_INITIALIZER` 或 `pthread_mutex_init`
  一次；永不销毁的静态锁直接在文件作用域初始化。
- 定时等待用 `clock_gettime(CLOCK_MONOTONIC)` + `pthread_cond_timedwait`，
  时间基准必须与 `pthread_condattr_setclock` 一致。

## 9. 注释

- 中文注释、`//` 行注释保留。禁止为了「看起来像 C」把解释性注释删掉：这些注释
  记录了为什么这样实现，是要保留的资产。
- 新增实现细节用 `// C: ...` 前缀标注与旧 C++ 实现的差异点。
