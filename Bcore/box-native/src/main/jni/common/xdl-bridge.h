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
// 拿到系统库里的 hidden 符号。本仓库**任何模块都不直接调 xdl_* / dlopen / dlsym**，
// 一律经过这里：句柄的打开/关闭、符号查找顺序、错误日志都只在这一个文件里。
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
bool box_xdl_address_info(void *address, xdl_info_t *info);

// 遍历已加载的 so。callback 返回非 0 时提前停止，其返回值即本函数返回值。
//
// 注意 flags：传 XDL_FULL_PATHNAME 时 dlpi_name 是绝对路径（默认只有 basename，
// 系统库的 basename 常常是空串）。
int box_xdl_iterate(int (*callback)(struct dl_phdr_info *info, size_t size, void *data),
                    void *data, int flags);

// 该 so 是否已在本进程里加载。lib_name 用 basename（"libart.so"）。
bool box_xdl_is_loaded(const char *lib_name);

#ifdef __cplusplus
}
#endif

#endif  // BOX_COMMON_XDL_BRIDGE_H
