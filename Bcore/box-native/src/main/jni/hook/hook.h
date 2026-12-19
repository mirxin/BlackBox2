#ifndef BOX_HOOK_HOOK_H
#define BOX_HOOK_HOOK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdatomic.h>

#include "dobby.h"

#ifdef __cplusplus
extern "C" {
#endif

// hook 层：编译期后端策略、原始实现槽、安装入口与 libc 符号安装器。
//
// 策略是编译期常量，运行期没有开关：同一进程只有一套后端库，运行期切换必然出现
// 「一半 hook 走 Dobby、一半走 ShadowHook」的撕裂状态。

// 必须是 #define 数值，不能是 enum：下面 hook_backend.c 用 `#if ... == ...` 做
// 编译期选择，而未定义成宏的 enum 标识符在 #if 里一律等于 0 —— 所有分支都会命中
// 第一个 `==`，宏配置完全失效（曾长期把 SHADOWHOOK+LSPLT 编成 SHADOWHOOK+BYTEHOOK，
// 日志里的 backend 名也是错的）。
#define BOX_HOOK_INLINE_NONE 0
#define BOX_HOOK_INLINE_DOBBY 1
#define BOX_HOOK_INLINE_SHADOWHOOK 2

#define BOX_HOOK_PLT_NONE 0
#define BOX_HOOK_PLT_BYTEHOOK 1
#define BOX_HOOK_PLT_LSPLT 2

// 「装没装上」与「入口是否原始字节」必须分开：否则 PLT 腿会把已跳向替换实现的
// 入口当原始实现发布。
typedef enum box_hook_inline_outcome {
    BOX_HOOK_INLINE_FAILED,           // 没改写成功，入口按原始字节处理
    BOX_HOOK_INLINE_INSTALLED,        // 本次改写成功，原始实现已发布
    BOX_HOOK_INLINE_ALREADY_HOOKED,   // 我们的补丁早已在此入口，没有新的原始实现可发布
    BOX_HOOK_INLINE_HOOKED_BY_OTHER,  // 入口已被别的框架改写，不能当原始实现用
} box_hook_inline_outcome_t;

// kDobby 需 12/16 字节补丁空间；kShadowhook 只写 4 字节但对短函数更安全，island 池有限。
#define BOX_HOOK_INLINE_FRAMEWORK BOX_HOOK_INLINE_DOBBY
#define BOX_HOOK_PLT_FRAMEWORK BOX_HOOK_PLT_LSPLT


// true = 所有已加载 ELF 的 GOT 都改；false = 只改访客 so 的（按 caller 过滤）。
#define BOX_HOOK_PLT_SCOPE_ALL true

#define BOX_HOOK_MAX_SEEN 512

// 被 hook 函数的原始实现。
//
// 只存一个地址：拆成「标志 + 指针」会读到标志已置位却拿到空指针。PLT 后端按 ELF
// 重复发布，故只认第一次写入。用 void* 而非按函数签名特化 —— 槽不需要知道签名，
// 取用方按自己的 typedef 转回去（见 io/io.h），整个仓库因此只需一份槽实现。
typedef struct box_hook_slot {
    _Atomic(void *) fn;
} box_hook_slot_t;

#define BOX_HOOK_SLOT_INIT {0}

// 一次性安装闸门。不能用「只执行一次」的语义：安装期间会重入 hook（Dobby 内部调
// dlsym/sysconf），必须区分「正在安装」与「已完成」。
typedef struct box_hook_once {
    _Atomic int state;
} box_hook_once_t;

#define BOX_HOOK_ONCE_IDLE 0
#define BOX_HOOK_ONCE_INSTALLING 1
#define BOX_HOOK_ONCE_DONE 2

#define BOX_HOOK_ONCE_INIT {BOX_HOOK_ONCE_IDLE}

// 一次安装请求。
typedef struct box_hook_install {
    const char *symbol;    // PLT 腿靠它在调用者 ELF 里定位 GOT 槽
    const char *callee;    // 限定 GOT 槽指向哪个库；NULL 不限定
    void *target;          // 已 dlsym 出来的地址
    dobby_dummy_func_t replacement;
    void (*publish)(dobby_dummy_func_t original, void *context);
    void *context;
    bool force_inline;
} box_hook_install_t;

// 批量安装用的一条符号说明。
typedef struct box_hook_spec {
    const char *symbol;
    void (*publish)(dobby_dummy_func_t original, void *context);
    dobby_dummy_func_t replacement;
    void *context;
    bool force_inline;
} box_hook_spec_t;

// libc（或任意库）符号安装器。非线程安全：由单次安装线程独占。关闭不撤销
// hook，也不 dlclose —— trampoline 必须活到进程结束。
typedef struct box_hook_installer {
    const char *library;
    void *handle;
    // true = library 属于系统库集合（libc.so / libdl.so / linker），安装器会在自己的
    // 句柄查不到符号时退到集合整体再查一遍。API 24 之前 dlopen / dl_iterate_phdr
    // 由 libdl.so 导出，而安装器统一按 "libc.so" 初始化，非这个回退就查不到。
    bool system_library;
    void *seen[BOX_HOOK_MAX_SEEN];
    size_t seen_count;
    size_t installed_count;
} box_hook_installer_t;

// 编译期策略查询。
bool box_hook_uses_inline(void);
bool box_hook_uses_plt(void);
const char *box_hook_inline_backend_name(void);
const char *box_hook_plt_backend_name(void);

// 槽操作。
void *box_hook_slot_get(const box_hook_slot_t *slot);
void *box_hook_slot_get2(const box_hook_slot_t *first, const box_hook_slot_t *second);
void box_hook_slot_publish(box_hook_slot_t *slot, void *fn);
bool box_hook_slot_available(const box_hook_slot_t *slot);

// 所有槽共用的发布回调：context 即 Slot 指针，与函数签名无关。
void box_hook_publish_to_slot(dobby_dummy_func_t original, void *context);

// 一次性闸门。begin 成功返回 true（本次负责执行）；finish 标记已完成。
bool box_hook_once_begin(box_hook_once_t *once);
void box_hook_once_finish(box_hook_once_t *once);
bool box_hook_once_done(const box_hook_once_t *once);

// 构造一条 spec（等价于旧的 make_spec）。
box_hook_spec_t box_hook_make_spec(const char *symbol, dobby_dummy_func_t replacement,
                                   box_hook_slot_t *slot, bool force_inline);

// 进程级初始化，幂等。返回值只描述 PLT 腿：没配 PLT 时为 true。
bool box_hook_prepare(void);
void box_hook_log_config(void);

// true = 入口已被拦住（不代表原始实现已交付）。可并发调用。
bool box_hook_install_request(const box_hook_install_t *request);

// 批量安装边界。安装器（box_hook_installer_install）批量登记时调用，避免每个符号都
// 触发一次全量 maps 扫描 + CommitHook（LSPlt 下会卡住几秒）。
void box_hook_batch_begin(void);
void box_hook_batch_end(void);

// 安装器。
void box_hook_installer_init(box_hook_installer_t *installer, const char *library);
void box_hook_installer_close(box_hook_installer_t *installer);
bool box_hook_installer_valid(const box_hook_installer_t *installer);
size_t box_hook_installer_installed_count(const box_hook_installer_t *installer);
bool box_hook_installer_hook(box_hook_installer_t *installer, const char *name,
                             dobby_dummy_func_t replacement, box_hook_slot_t *slot,
                             bool force_inline);
size_t box_hook_installer_install(box_hook_installer_t *installer, const box_hook_spec_t *specs,
                                  size_t count);

#ifdef __cplusplus
}
#endif

#endif  // BOX_HOOK_HOOK_H
