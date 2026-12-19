#ifndef BOX_COMMON_XDL_BRIDGE_H
#define BOX_COMMON_XDL_BRIDGE_H

#include <link.h>
#include <stdbool.h>
#include <stddef.h>

#include "xdl.h"

#ifdef __cplusplus
extern "C" {
#endif

// ---------------------------------------------------------------------------
// xDL 的唯一入口
// ---------------------------------------------------------------------------
//
// xDL（Bcore/box-native/xDL，vendored）绕开 linker 的命名空间直接解析 ELF，因此能
// 拿到系统库里的 hidden 符号。本仓库**任何模块都不直接调 xdl_* / dlopen / dlsym /
// dl_iterate_phdr**，一律经过这里：句柄的打开/关闭、符号查找顺序、错误日志都只在这
// 一个文件里。
//
// 唯一豁免：`Bcore/box-native/src/main/jni/crc/crc_svcbridge.c` 这类**自己按文件解析
// ELF** 的模块不需要 xDL 的符号查找（它们要的是段表，不是符号），但它们的「枚举已加载
// 模块」仍然走 box_xdl_iterate。插件（`box-plugins/plugin-xposed`）另编一份 xDL 是因为
// `System.load(绝对路径)` 给它建的是独立命名空间 —— 它调不到本库的 box_xdl_*。
//
// 为什么必须有这一层（真机踩过的两条）：
//
//   1. **命名空间**。Android 7 起 linker 有 classloader-namespace，APEX / 系统私有
//      路径下的库不在应用命名空间里，`dlopen` 按名字和绝对路径都会被拒：
//        W linker: library "/apex/com.android.art/lib64/libart.so" ...
//                  is not accessible for the namespace: [name="clns-10", ...]
//      xDL 直接读 /proc/self/maps + ELF，不经过 linker 的可见性检查。
//
//   2. **hidden 符号**。系统库用 hidden visibility 编译时，内部符号不在 .dynsym
//      （`dlsym` / `xdl_sym` 只查 .dynsym），只在 .symtab 或 .gnu_debugdata 里
//      （`xdl_dsym` 查这两处）。所以查找顺序必须是「先 dlsym 后 dsym」：dlsym 便宜，
//      dsym 要读文件甚至解 xz。
//
// 线程安全：句柄本身由调用方持有，xDL 内部对同一 handle 的并发查找是安全的。
// 下面的 box_xdl_sym_* 便捷函数每次自己 open/close，适合低频调用；高频路径请用
// box_xdl_open 拿句柄后复用。
//
// ---------------------------------------------------------------------------
// 升级到 xDL 后，本仓库的符号解析分成四类入口
// ---------------------------------------------------------------------------
//
//   1. **系统库导出符号**（dlopen / android_dlopen_ext / mprotect / dl_iterate_phdr /
//      __system_property_*）：`box_xdl_system_sym`。这些符号在 Android 24 之前住在
//      libdl.so、之后并进 libc.so，所以按「libc → libdl」顺序找；全静默，
//      因为安装器会成百次地问「这个别名在不在」。
//   2. **linker 私有符号**（__loader_dlopen / __loader_dl_iterate_phdr / __dl__ZL*）：
//      `box_xdl_linker_sym`。只有 linker 自己导出，libc 里那条 `b` 只是跳板。
//   3. **任意库的普通符号**（安装器按 library 名解析）：`box_xdl_open` 拿句柄 +
//      `box_xdl_sym_export` 查，或 `box_xdl_system_handle` 复用缓存句柄。
//   4. **地址反查**（本库目录、符号边界）：`box_xdl_address_info`。

// ---------------------------------------------------------------------------
// 句柄
// ---------------------------------------------------------------------------

// 打开一个已加载（或在搜索路径里）的库。lib_name 可以是名字（"libart.so"）或
// 绝对路径。找不到返回 NULL 并打一条 WARN。
//
// flags 见 xdl.h：XDL_DEFAULT / XDL_TRY_FORCE_LOAD / XDL_ALWAYS_FORCE_LOAD。
// **默认用 XDL_DEFAULT**：FORCE_LOAD 会去 dlopen 并执行构造函数，对系统库没有意义
// 且有副作用。
void *box_xdl_open(const char *lib_name, int flags);

// 关闭句柄。NULL 安全。返回值是 xDL 内部的 linker handle（只有用 FORCE_LOAD 打开时
// 才非 NULL，对应一次真正的 dlopen 引用），原样透传，正常用法直接忽略即可。
void *box_xdl_close(void *handle);

// 静默 + 进程级缓存的句柄，初始化阶段被上百次调用时用这个。
//
// lib_name 传 NULL 等价于 "libc.so"。只解析**已加载**的库（XDL_DEFAULT），不会触发
// 真正的 dlopen —— 传入尚未加载的库名只会得到 NULL。失败同样缓存，避免初始化阶段
// 反复扫 linker 表。
//
// 缓存里的句柄活到进程结束，**不要**对它调 box_xdl_close。
void *box_xdl_system_handle(const char *lib_name);

// lib_name 是否属于系统库集合（libc.so / libdl.so / linker / ld-android.so）。
// 安装器用它决定要不要在查不到符号时退到「集合整体」再查一遍。
bool box_xdl_is_system_library(const char *lib_name);

// 「这个 so 能不能被加载」的探测：静默。
//
// 已加载时直接返回 true。未加载时走 xDL 的 force-load 路径（XDL_TRY_FORCE_LOAD）：
// 它不经过调用者的命名空间，而是找到 linker 的 do_dlopen 并用一个**系统库的**
// caller addr 去调 —— 所以插件那种独立命名空间里 `dlopen("libfoo.so")` 会失败、
// 这里却可能成功。代价是它真的会加载并执行 constructor。
//
// 只用于诊断（shadowhook 初始化失败时判断「探测库是没解包还是 linker 扫不到」）。
// 正常业务路径不要用它 —— 它会改变进程的加载状态。
bool box_xdl_probe_loadable(const char *lib_name);

// ---------------------------------------------------------------------------
// 符号查找
// ---------------------------------------------------------------------------

// 在句柄里查符号：**先 .dynsym 后 .symtab/.gnu_debugdata**。
//
// symbol_size 可为 NULL。找不到返回 NULL（不打日志，调用方按自己的语义处理）。
void *box_xdl_sym(void *handle, const char *symbol, size_t *symbol_size);

// 只查 .dynsym（等价 dlsym 的语义，但不受命名空间限制）。快。
void *box_xdl_sym_export(void *handle, const char *symbol, size_t *symbol_size);

// 只查 .symtab / .gnu_debugdata（hidden 符号在这里）。慢，会读文件、可能解 xz。
void *box_xdl_sym_hidden(void *handle, const char *symbol, size_t *symbol_size);

// 句柄对应的库本身：绝对路径、load bias（即 dlpi_addr）、程序头表。
//
// 需要「自己按文件解析 ELF」的调用方（目前只有 lsplant 的 ElfImage，它要给 lsplant
// 提供**前缀**符号查找，而 xDL 只支持精确名）用它拿到路径与基址，不必再自己枚举
// linker。任一输出参数可为 NULL。句柄无效或取不到信息时返回 false。
bool box_xdl_library_info(void *handle, const char **path, uintptr_t *load_bias,
                          const void **phdr, size_t *phnum);

// 系统库集合里的导出符号，静默查找（libc.so → libdl.so → linker）。
//
// 这是「调用方真正跳到的那条入口」：dlopen / android_dlopen_ext / dl_iterate_phdr
// 在 API 24 之前由 libdl.so 导出，之后并进 libc.so；linker 里那条只是跳板。
// 找不到返回 NULL，**不打日志** —— 安装器会成百次地试探不存在的别名。
void *box_xdl_system_sym(const char *symbol, size_t *symbol_size);

// linker 自己导出的符号（__loader_dlopen / __loader_dl_iterate_phdr / __dl__ZL*）。
// 先 .dynsym 后 .symtab：loader 的 C++ 内部符号（如 __dl__ZL10g_dl_mutex）只在
// 后者里。静默。
void *box_xdl_linker_sym(const char *symbol, size_t *symbol_size);

// ---------------------------------------------------------------------------
// 便捷函数：一次完成 open + sym + close
// ---------------------------------------------------------------------------

// 打开 lib_name 查一个符号后立刻关闭。低频调用用这个就够。
//
// 失败时返回 NULL 并打一条 WARN（带库名与符号名），因为这类失败基本都是
// 「库没加载 / 符号名变了」，属于需要人看的配置问题。
void *box_xdl_lookup(const char *lib_name, const char *symbol, size_t *symbol_size);

// 同上，但只查 .dynsym / 只查 .symtab，供需要区分两种语义的调用方使用。
void *box_xdl_lookup_export(const char *lib_name, const char *symbol, size_t *symbol_size);
void *box_xdl_lookup_hidden(const char *lib_name, const char *symbol, size_t *symbol_size);

// ---------------------------------------------------------------------------
// 反查与遍历
// ---------------------------------------------------------------------------

// 地址反查所属库与最近的符号。找到返回 true。
//
// 与 dladdr 的差别：能反查到 hidden 符号（dladdr 只认 .dynsym）。
//
// 代价须知：这条路径会**枚举 linker 表**（xdl_open_by_addr → xdl_iterate_phdr），
// 首次反查某个 so 时比 dladdr 慢一到两个数量级，之后命中缓存就是一次链表扫描。
// 所以：安装 / 诊断路径可以随便用，热路径（每个 read / 每次 dl_iterate_phdr 回调）
// 不要用 —— 需要热路径判定时自己先算好地址区间（见 hide/phdr_hider.c）。
//
// 不是可重入的：内部有一把静态互斥锁（xDL 的缓存链表本身无锁，并发写会坏）。所以
// **不能**在 hook 掉了 dl_iterate_phdr 之后、再从那条路径回调进来调它。
bool box_xdl_address_info(void *address, xdl_info_t *info);

// 遍历已加载的 so。callback 返回非 0 时提前停止，其返回值即本函数返回值。
//
// 注意 flags：传 XDL_FULL_PATHNAME 时 dlpi_name 是绝对路径（默认只有 basename，
// 系统库的 basename 常常是空串）。
int box_xdl_iterate(int (*callback)(struct dl_phdr_info *info, size_t size, void *data),
                    void *data, int flags);

// 该 so 是否已在本进程里加载。lib_name 用 basename（"libart.so"）。
bool box_xdl_is_loaded(const char *lib_name);

// 主可执行映像（dl_iterate_phdr 里 dlpi_name 为空、dlpi_addr 非 0 的那一条）。
//
// 为什么不能直接用 box_xdl_iterate：xDL 会把「dlpi_name 为空」的条目当成无效 ELF
// 跳过（xdl_iterate_by_linker_cb 的 `'\0' == info->dlpi_name[0]` 分支），而主可执行
// 映像正是这一条。所以这里在桥接层内部用一次 dl_iterate_phdr —— 本仓库唯一允许绕过
// xDL 的枚举点，其余模块一律走 box_xdl_*。
//
// 任一输出参数可为 NULL。找到返回 true；load_bias == 0 表示非 PIE（地址 0 无法反查
// 路径，调用方要退回 /proc/self/exe）。
bool box_xdl_main_executable(void **phdr, size_t *phnum, uintptr_t *load_bias);

#ifdef __cplusplus
}
#endif

#endif  // BOX_COMMON_XDL_BRIDGE_H
