#ifndef BOX_SYSCALL_H
#define BOX_SYSCALL_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <dobby.h>

#include "common/containers.h"

#ifdef __cplusplus
extern "C" {
#endif

// svc #0 站点扫描 / 插桩 / 库加载监听。
//
// 只插桩应用 SO：应用调用 libc 封装（openat/read...）时 svc 在 libc.so 里，
// 不命中本模块的回调。插桩会改写应用 SO 的代码字节，因此只给已有消费者的
// syscall 号装站点（见 syscall_hook.c 的 hook_syscall_site）。

typedef struct box_syscall_maps_entry {
    uintptr_t start;
    uintptr_t end;
    uint64_t offset;
    char perm[8];
    char path[PATH_MAX];
} box_syscall_maps_entry_t;

typedef struct box_syscall_memory_range_state {
    bool fully_mapped;
    bool all_executable;
    bool all_readable;
} box_syscall_memory_range_state_t;

typedef struct box_syscall_code_page_protection {
    uintptr_t page;
    int protection;
} box_syscall_code_page_protection_t;

typedef struct box_syscall_exec_range {
    uintptr_t start;
    uintptr_t end;
} box_syscall_exec_range_t;

// 可增长的可执行区间表。替代 std::vector<ExecRange>。
typedef struct box_syscall_exec_range_list {
    box_syscall_exec_range_t *items;
    size_t count;
    size_t capacity;
} box_syscall_exec_range_list_t;

#define BOX_SYSCALL_EXEC_RANGE_LIST_INIT {NULL, 0, 0}

void box_syscall_exec_range_list_clear(box_syscall_exec_range_list_t *list);
bool box_syscall_exec_range_list_push(box_syscall_exec_range_list_t *list, uintptr_t start,
                                      uintptr_t end);

typedef void (*box_syscall_svc_observer_t)(void *site, DobbyRegisterContext *context);
typedef void (*box_syscall_library_load_observer_t)(const char *path);
typedef bool (*box_syscall_site_visitor_t)(const char *source, int syscall_number, void *site);
typedef bool (*box_syscall_maps_visitor_t)(const box_syscall_maps_entry_t *entry, void *context);

#define BOX_SYSCALL_MAX_SVC_OBSERVERS 16
#define BOX_SYSCALL_MASK_BITS 512
#define BOX_SYSCALL_MAX_LIBRARY_LOAD_OBSERVERS 4

// mprotect 增加执行权限时扫描目标内存（只发现、不 hook）。编译期开关：
// 关闭时整个 exec-mem 监听连同 226 的站点都不会装。
//
// 默认 0：观察回调（`syscall/mprotect.c::observe_syscall_site`）是空壳，扫出来的站点
// 一个都不用，但每次 `mprotect(+X)` 都要付两遍全量 `/proc/self/maps` 解析 + 按区间
// 64KB 分块读内存 + 逐 4 字节扫 svc 的钱（`scan_before_exec_grant` →
// `query_memory_range` → `scan_memory_range` 内部再 `query_memory_range` 一次）。
// ART 的 vdex/JIT、linker 的重定位、Unity 的自解压都会在启动期大量 mprotect(+X)，
// 这笔纯浪费直接落在访客 bind 的同步路径上。
// 旧实现（`0.7.86` 及之前）对应的是运行期 `all_executive_mem_syscall_hook{false}`，
// 即默认关闭；这里是把它恢复成默认关闭，并保留编译期打开的入口。
// 打开它还会让 `box_syscall_install_hooks()` 无条件 `mark_intercepted(__NR_mprotect)`，
// 从而让 `load_tracking_needed()` 恒真 —— 每次 dlopen 都要改写调用方（应用 SO）的
// 返回点字节（§5.7C：AOB 特征码扫描失败）。
#define BOX_SYSCALL_ALL_EXECUTIVE_MEM_HOOK 0

// DobbyInstrument 共用全局执行内存池并改写页表，不保证线程安全，所有安装路径必须
// 串行。持锁期间不跑业务回调：回调再次 instrument 会在不可重入的 mutex 上自锁。
pthread_mutex_t *box_syscall_patch_mutex(void);

// 补丁串行化的作用域守卫（等价于旧的 PatchGuard）。用法：
//   box_syscall_patch_guard_t guard;
//   box_syscall_patch_guard_enter(&guard);
//   ...
//   box_syscall_patch_guard_leave(&guard);
typedef struct box_syscall_patch_guard {
    pthread_mutex_t *mutex;
} box_syscall_patch_guard_t;

void box_syscall_patch_guard_enter(box_syscall_patch_guard_t *guard);
void box_syscall_patch_guard_leave(box_syscall_patch_guard_t *guard);

// 逐行遍历 /proc/self/maps，visit 返回 false 提前结束。返回 false 仅表示 maps 打不开。
//
// 内部走 raw syscall，不经 libc 的 open/read：本函数会在 Dobby 回调里被调用，走被
// hook 的 read 会递归，hide 模块的 fd 记账也不允许绕过。
bool box_syscall_for_each_maps_entry(box_syscall_maps_visitor_t visit, void *context);

const char *box_syscall_basename_of(const char *path);

// 去掉 maps 路径末尾的 " (deleted)"。结果写进 out（返回 out）；容量不足时截断。
const char *box_syscall_strip_deleted_suffix(const char *path, char *out, size_t capacity);

// foo.so / foo.so.1：排除 .apk / .oat / .vdex 等同样会被 mmap 的文件。
bool box_syscall_path_has_shared_object_suffix(const char *path);

bool box_syscall_is_system_library_path(const char *path);

// 应用 so：绝对路径、共享库后缀、不在系统库目录、不是本框架自己加载的库。
bool box_syscall_is_app_so_path(const char *path);

// dlopen 请求路径的快速过滤，避免每次加载都解析 maps。
bool box_syscall_is_worth_scanning(const char *requested_path);

// 区间有空洞时返回 true 但 fully_mapped == false。
bool box_syscall_query_memory_range(uintptr_t address, size_t length,
                                    box_syscall_memory_range_state_t *state);

// 扫描和安装都可能与 dlclose / mprotect(PROT_NONE) 并发，所以从不直接解引用目标
// 内存：读一律走 raw process_vm_readv（crc 模块 hook 了 libc 版本并在 pid == self
// 时返回替换后的数据）。返回实际拷入 out 的字节数：页不可读时小于 size，完全失败为 0。
size_t box_syscall_read_self_memory(uintptr_t address, void *out, size_t size);

size_t box_syscall_page_size_bytes(void);

bool box_syscall_is_syscall_instruction(uintptr_t address);

// Dobby 往这一页写补丁前确认：页完整落在一个可读可执行的映射里，且加写权限能成功
// 再恢复 —— MAP_SHARED 只读文件映射上 mprotect(PROT_WRITE) 会 EACCES，而 Dobby 的
// memcpy 不检查返回值。
bool box_syscall_prepare_code_page_for_patch(uintptr_t address);

// 记录 [address, address + length) 覆盖到的每一页的当前权限。
//
// DobbyCodePatch 会把改写到的每一页强制设成 r-x 且不还原，所以必须在补丁之前记
// 下来。返回实际记录到的页数；跨映射的页会被跳过。
size_t box_syscall_capture_code_pages(uintptr_t address, size_t length,
                                      box_syscall_code_page_protection_t *out, size_t capacity);

// 只补回原本含 PROT_WRITE 的页（JIT / 自解压 stub / direct-patch 代码）。
void box_syscall_restore_code_pages(const box_syscall_code_page_protection_t *pages,
                                    size_t count);

// 无条件恢复每一页：ShadowHook 的 arm64 补丁把普通代码段也留在 rwxp，不还原会让
// /proc/self/maps 里出现「可写可执行」的 libc 代码页。
void box_syscall_restore_code_pages_strict(const box_syscall_code_page_protection_t *pages,
                                           size_t count);

// 区间一定来自 maps 的 r+x 映射，可直接读；maps 打不开时宁可不扫，也不退回纯 ELF
// 段（那会去读已被 mprotect 掉的不可读页）。
bool box_syscall_collect_exec_maps_ranges(const char *file_path,
                                          box_syscall_exec_range_list_t *out);

// phdr 用 const void* 传入，避免头文件把 <link.h> / ElfW 暴露给调用方。
void box_syscall_collect_exec_elf_ranges(const char *path, uintptr_t load_bias,
                                         const void *phdr, size_t phnum,
                                         box_syscall_exec_range_list_t *out);

// 匹配顺序：完整路径 → basename（仅当唯一）→ 纯 maps r+x 兜底。
bool box_syscall_collect_loaded_library_ranges(const char *path,
                                               box_syscall_exec_range_list_t *out);

// 枚举 linker 表需要 linker 锁（box_xdl_iterate 内部仍然走 dl_iterate_phdr），加载
// 线程还卡在 dlopen 里时这里会阻塞，返回即说明加载已完成，可当作就绪判据。
bool box_syscall_is_library_linked(const char *path);

// main executable 的可执行区间。返回 false 表示它是系统程序（app_process /
// linker64），不是「直接启动的应用 ELF」。成功时把可执行文件路径写进 path_out。
bool box_syscall_collect_main_executable_ranges(char *path_out, size_t path_capacity,
                                                box_syscall_exec_range_list_t *out);

// source 仅用于日志；syscall_number 为 -1 表示静态不可知；返回 false 中止扫描。
// 输入区间必须整段可读（require_executable 时还必须可执行），否则一个站点都不扫
// （fail-closed）。
int box_syscall_scan_memory_range(const char *source, uintptr_t start, uintptr_t end,
                                  box_syscall_site_visitor_t visitor, bool *aborted,
                                  bool require_executable);

int box_syscall_scan_exec_ranges(const char *source,
                                 const box_syscall_exec_range_list_t *ranges,
                                 box_syscall_site_visitor_t visitor);

// 从 maps 解析真实映射路径，对其中属于应用 so 的库扫描当前可执行区间。
// 只有成功解析出区间才记为已扫描，否则下次同名加载会重试。
int box_syscall_scan_loaded_library(const char *requested_path,
                                    box_syscall_site_visitor_t visitor);

int box_syscall_scan_main_executable(box_syscall_site_visitor_t visitor);

// maps 里存在 libart.so / libandroid_runtime.so 即为 Android Java 进程。
bool box_syscall_is_android_java_process(void);

int box_syscall_record_virtual_application_libraries(box_syscall_site_visitor_t visitor);

// 标记某个 syscall 号需要被 svc 站点观察。必须在 svc 站点安装前调用。
void box_syscall_mark_intercepted(int syscall_number);
bool box_syscall_is_intercepted(int syscall_number);

// 同一 syscall 号可注册多个观察者，重复注册忽略。表满返回 false。
bool box_syscall_register_svc_observer(int syscall_number, box_syscall_svc_observer_t observer);

void box_syscall_dispatch_svc_observers(int syscall_number, void *site,
                                        DobbyRegisterContext *context);

// 新应用 SO 加载完成（linker 可见）时的同步通知。回调跑在 dlopen 返回点所在的
// 线程上：此时 linker 已发布该 so，而调用方才刚拿到句柄。回调里不要 dlopen、
// 不要长时间阻塞。
bool box_syscall_register_library_load_observer(box_syscall_library_load_observer_t observer);

// 安装加载入口观察点（BOX_SYSCALL_ALL_EXECUTIVE_MEM_HOOK 时一并装 mprotect 监听）。
// 幂等；全部失败时允许重试。
int box_syscall_install_raw_syscall_hook(void);

void box_syscall_preload_init(void);

// 具体 syscall 语义：每个 syscall 一个文件，装配点在 hooks.c。
void box_syscall_install_hooks(void);
int box_syscall_install_mprotect_hook(void);
bool box_syscall_mprotect_hook_installed(void);
void box_syscall_on_mprotect(void *site, DobbyRegisterContext *context);

#ifdef __cplusplus
}
#endif

#endif  // BOX_SYSCALL_H
