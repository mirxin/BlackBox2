#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "hide/hide.h"

#include <limits.h>
#include <link.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "common/util.h"
#include "common/xdl-bridge.h"
#include "config/config.h"
#include "hook/hook.h"
#include "log.h"

typedef int (*box_hide_iterate_fn_t)(int (*)(struct dl_phdr_info *, size_t, void *), void *);

static box_hook_slot_t g_original = BOX_HOOK_SLOT_INIT;
static _Atomic bool g_installed = false;

// 运行期由其它模块（link）追加的伪装判定。
static _Atomic(box_hide_extra_disguise_matcher_t) g_extra_matcher = NULL;

// 本库所在目录（以 '/' 结尾，可能是空串）。
// C: 旧实现用 std::string 保存目录；这里用定长数组 + 实际长度，空串就是长度 0。
static char g_own_directory[PATH_MAX];
static size_t g_own_directory_length = 0;

// 本库自己的地址区间（含所有 PT_LOAD 的那一段，绝对地址）。由安装时解析自己的程序
// 头得到。0/0 表示没解析出来 —— 此时判定一律回退到「算框架自己的」。
static uintptr_t g_own_low = 0;
static uintptr_t g_own_high = 0;

static bool own_directory_is_empty(void) {
    return g_own_directory_length == 0;
}

// 从程序头算出本库所有 PT_LOAD 覆盖的地址区间。只在安装时跑一次。
//
// 注意 load_bias 是 `dlpi_addr`（**不是** ELF 头地址）：首个 PT_LOAD 的 p_vaddr 未必
// 等于 0，所以每个段的绝对地址是 `load_bias + p_vaddr`。这也是不能用
// `xdl_info.dli_fbase` 当 ELF 头直接读 e_phoff 的原因 —— xDL 的 dli_fbase 是 load
// bias（与 bionic dladdr 的 dli_fbase 语义不同，后者是 soinfo::base）。
static void resolve_own_range(uintptr_t load_bias, const void *phdr, size_t phnum) {
    if (phdr == NULL || phnum == 0) {
        return;
    }
    const ElfW(Phdr) *headers = (const ElfW(Phdr) *)phdr;
    uintptr_t low = UINTPTR_MAX;
    uintptr_t high = 0;
    for (size_t i = 0; i < phnum; ++i) {
        const ElfW(Phdr) *ph = &headers[i];
        if (ph->p_type != PT_LOAD) {
            continue;
        }
        const uintptr_t begin = load_bias + (uintptr_t)ph->p_vaddr;
        const uintptr_t end = begin + (uintptr_t)ph->p_memsz;
        if (begin < low) {
            low = begin;
        }
        if (end > high) {
            high = end;
        }
    }
    if (low == UINTPTR_MAX || high <= low) {
        return;
    }
    g_own_low = low;
    g_own_high = high;
}

// 需要在外部枚举者眼里“改个名字”的模块。
static bool needs_disguise(const char *path) {
    if (path == NULL || path[0] != '/') {
        return false;
    }
    if (!own_directory_is_empty() &&
        strncmp(path, g_own_directory, g_own_directory_length) == 0) {
        return true;
    }
    // 框架自有目录（插件缓存 / 虚拟系统镜像 / 访客 shim）与自有库名单。
    if (box_config_is_owned_directory(path)) {
        return true;
    }
    if (box_config_is_self_library(box_util_base_name(path))) {
        return true;
    }

    // 运行期下发的名单（link 模块）。放在最后，避免每次枚举都对热路径多一次原子读。
    box_hide_extra_disguise_matcher_t extra =
            atomic_load_explicit(&g_extra_matcher, memory_order_acquire);
    return extra != NULL && extra(path);
}

// 伪装成系统目录下的同名库：检测方只看路径前缀（/apex、/system、/vendor...）。
// 只改名字、不动 dlpi_addr / dlpi_phdr，unwinder 仍然能拿到这条记录的映射信息。
static const char *disguised_name(const char *path, char *buffer, size_t size) {
    snprintf(buffer, size, "/apex/com.android.runtime/lib64/%s", box_util_base_name(path));
    return buffer;
}

// 回调函数是否属于本库（框架自己的枚举）。
//
// 不能用“调用者返回地址”判断：dl_iterate_phdr 可能被内联/尾调用，返回地址不一定
// 可信；而回调函数指针是稳定的，且框架自己的回调都在本库里。
//
// 判据是**地址区间**，不是 dli_fname 前缀：本库所有代码都在 [g_own_low, g_own_high)
// 里，一次整数比较就够。旧实现用 dladdr + 目录前缀比较，在每次枚举回调上都要做一次符号反查；
// 换成 xDL 之后这条路径更贵（xdl_addr 首次未命中要枚举 linker 表，而那次枚举会再次
// 回到**本函数 hook 的** dl_iterate_phdr —— 没有防重入就是无限递归）。
//
// 区间判定同时解决了这个重入问题：xdl_addr 内部那次枚举的回调指针也落在本库里，
// 一样被判成「框架自己的」，于是直接原样透传，不再进 resolve。
static bool callback_is_framework(const void *callback) {
    if (g_own_low == 0 || g_own_high <= g_own_low) {
        // 解析不出来时宁可不过滤，避免把框架自己的扫描也藏掉。
        return true;
    }
    const uintptr_t address = (uintptr_t)callback;
    return address >= g_own_low && address < g_own_high;
}

// 解一条 ARM64 无条件直接跳转 b <imm26>，返回目标地址；不是 b 则返回 NULL。
// bionic 的 libc 里 dl_iterate_phdr 往往就是一条跳到 linker 的 b。
static void *decode_branch_target(void *function) {
    if (function == NULL) {
        return NULL;
    }
    const uint32_t word = *(const uint32_t *)function;
    if ((word & 0xFC000000u) != 0x14000000u) {
        return NULL;
    }
    // 符号扩展 imm26。
    const int32_t imm = (int32_t)(word << 6) >> 6;
    return (uint8_t *)function + (ptrdiff_t)imm * 4;
}

typedef struct box_hide_bridge {
    int (*callback)(struct dl_phdr_info *, size_t, void *);
    void *data;
} box_hide_bridge_t;

static int filtered_callback(struct dl_phdr_info *info, size_t size, void *data) {
    box_hide_bridge_t *bridge = (box_hide_bridge_t *)data;
    if (info == NULL || !needs_disguise(info->dlpi_name)) {
        return bridge->callback(info, size, bridge->data);
    }

    // 复制一份 info 再换名字：调用方看到的 name 是系统路径，其余字段原样透传。
    struct dl_phdr_info copy;
    memset(&copy, 0, sizeof(copy));
    const size_t copy_size = size < sizeof(copy) ? size : sizeof(copy);
    memcpy(&copy, info, copy_size);
    char name[PATH_MAX];
    copy.dlpi_name = disguised_name(info->dlpi_name, name, sizeof(name));
    // size 必须跟着复制后的实际有效长度收窄：调用方的 size 可能来自更新的平台头文件
    // （比本库编译时的 struct dl_phdr_info 更大），原样透传会让回调按更大结构去读栈上
    // 这份 copy，读到越界数据。
    return bridge->callback(&copy, copy_size, bridge->data);
}

static int hooked_iterate(int (*callback)(struct dl_phdr_info *, size_t, void *), void *data) {
    box_hide_iterate_fn_t original = (box_hide_iterate_fn_t)box_hook_slot_get(&g_original);
    if (original == NULL) {
        return 0;
    }
    if (callback == NULL || callback_is_framework((const void *)(void (*)(void))callback)) {
        return original(callback, data);
    }

    box_hide_bridge_t bridge;
    bridge.callback = callback;
    bridge.data = data;
    return original(&filtered_callback, &bridge);
}

int box_hide_install_phdr_hider(const char *own_directory) {
    if (atomic_load_explicit(&g_installed, memory_order_acquire)) {
        return 0;
    }

    if (own_directory != NULL && own_directory[0] == '/') {
        const size_t length = strnlen(own_directory, sizeof(g_own_directory) - 1);
        memcpy(g_own_directory, own_directory, length);
        g_own_directory[length] = '\0';
        g_own_directory_length = length;
    }

    // 求本库自己的 load bias 与程序头。这一步必须在装 hook 之前做 —— xdl_addr 缓存
    // 未命中时会枚举 linker 表，而那次枚举会走到本文件马上就要 hook 的
    // dl_iterate_phdr 上。装好之后再反查就会撞上重入（旧实现靠 thread_local 标记挡，
    // 现在靠下面 callback_is_framework 的地址区间挡）。
    //
    // 一次 xdl_addr 就够：它同时给出 dli_fbase（load bias）、dlpi_phdr 与 dlpi_phnum，
    // 不需要再按路径 open 一遍。
    //
    // ⚠️ 用的是 xDL 的 dli_fbase（= load_bias = dlpi_addr），**不是** bionic dladdr 的
    // dli_fbase（= soinfo::base = load_bias + 首个 PT_LOAD 的 p_vaddr）。两者在
    // p_vaddr != 0 的 so 上差一个常量，按 ELF 头去读 e_phoff 就是越界。
    // 这里直接用它配合 dlpi_phdr 算区间，不做任何 ELF 头解析，所以没有这个问题。
    xdl_info_t info;
    memset(&info, 0, sizeof(info));
    if (box_xdl_address_info((void *)(void (*)(void))&box_hide_install_phdr_hider, &info)) {
        // 逐个 PT_LOAD 算出本库的地址区间：后续每次枚举回调都要用。
        resolve_own_range((uintptr_t)info.dli_fbase, info.dlpi_phdr, info.dlpi_phnum);
    }

    bool hooked = false;

    // 首选 libc 导出的 dl_iterate_phdr。bionic 里它常常只是一条 4 字节跳转，装不下
    // Dobby 的 12/16 字节补丁，安装器会主动跳过。
    //
    // 用 force_inline 明确“不要落到 PLT 腿”：这一次安装必须进程级生效（宿主进程、
    // 系统库、dlsym 指针都要拦住），走 PLT 腿只会登记一个长期任务并返回“已安装”，
    // 把下面的保底路径挡掉。
    box_hook_installer_t installer;
    box_hook_installer_init(&installer, "libc.so");
    if (box_hook_installer_valid(&installer)) {
        hooked = box_hook_installer_hook(&installer, "dl_iterate_phdr",
                                         (dobby_dummy_func_t)(void (*)(void))&hooked_iterate,
                                         &g_original, /*force_inline=*/true);
    }

    // 退路：直接 hook linker 的真实实现 __loader_dl_iterate_phdr。libc 的那条 4 字节
    // b 仍然会落到这里，所以对外行为一致。
    //
    // __loader_dl_iterate_phdr 只在 linker 自己里（ld-android.so / linker64），libc 的
    // .dynsym 没有这个符号 —— 所以走 box_xdl_linker_sym，它按 linker 的库查 .dynsym
    // 与 .symtab。旧实现先 dlsym(RTLD_DEFAULT) 再 dlopen("ld-android.so")，
    // 这两条在独立命名空间的进程里都会被拒。
    if (!hooked) {
        void *target = box_xdl_linker_sym("__loader_dl_iterate_phdr", NULL);
        if (target == NULL) {
            // 最坏情况：连 linker 的导出表都拿不到，就直接从 libc 的
            // dl_iterate_phdr 入口解那条 b 的目标地址。
            void *libc_entry = box_xdl_system_sym("dl_iterate_phdr", NULL);
            target = decode_branch_target(libc_entry);
            if (target == libc_entry) {
                target = NULL;
            }
        }
        if (target != NULL) {
            // 这个符号在 linker 里（ld-android.so），不是 libc 导出的，PLT 腿要按
            // linker 限定 GOT 槽，否则一个都匹配不上。
            box_hook_install_t request;
            request.symbol = "__loader_dl_iterate_phdr";
            request.callee = "ld-android.so";
            request.target = target;
            request.replacement = (dobby_dummy_func_t)(void (*)(void))&hooked_iterate;
            request.publish = &box_hook_publish_to_slot;
            request.context = &g_original;
            request.force_inline = true;
            hooked = box_hook_install_request(&request);
        }
    }

    if (!hooked) {
        LOGW("hide: hook dl_iterate_phdr failed; module list stays visible");
        return 0;
    }

    atomic_store_explicit(&g_installed, true, memory_order_release);
    LOGI("hide: dl_iterate_phdr hider installed (own dir=%s)",
         own_directory_is_empty() ? "<unknown>" : g_own_directory);
    return 1;
}

bool box_hide_phdr_hider_installed(void) {
    return atomic_load_explicit(&g_installed, memory_order_acquire);
}

void box_hide_set_extra_disguise_matcher(box_hide_extra_disguise_matcher_t matcher) {
    atomic_store_explicit(&g_extra_matcher, matcher, memory_order_release);
}
