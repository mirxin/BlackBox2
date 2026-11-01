#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include "io_hooks.h"
#include "io_state.h"
#include "redirect.h"
#include "syscall_util.h"

// 临时名字模板。
//
// libc 在 O_EXCL/EEXIST 冲突时会反复重试同一个模板串，模板必须一开始就是虚拟
// 路径，否则生成的文件会落到真实 /data/data 或 /sdcard 下。映射后的真实路径与
// 虚拟路径长度不同，调用方缓冲只保证装得下原模板，所以真实路径只放线程局部缓冲，
// 返回前再把被随机化的尾部等长拷回原模板。
namespace box::io {
namespace {

// libc 要求模板尾部至少有这么多连续 'X'（见 mktemp.c 的 MIN_X）。
constexpr size_t kMinPlaceholders = 6;
// libc 的 mktemp 重试次数上限（见 bionic mktemp.c）。
constexpr int kAttempts = 100;
// 与 libc 一致的候选字符集（62 个字符，用取模选中）。
constexpr char kTempAlphabet[] =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";

// 映射后的模板放线程局部存储而不是栈上：这些 hook 可能跑在栈很小的线程里
// （Kotlin 协程 worker、Binder、vfork 子进程复用调用方线程栈），再多 4 KB 栈帧
// 就是一次 SEGV_ACCERR。线程局部缓冲重入时直接放弃映射（透传原模板），
// 语义上只是那次不走虚拟化，不会崩。
struct TemplateScratch {
    char buffer[PATH_MAX];
    bool in_use = false;
};

thread_local TemplateScratch g_template_scratch;

class TemplatePath {
public:
    TemplatePath(char *path_template, int suffix_length) : original_(path_template) {
        if (path_template == nullptr) {
            return;
        }

        // 随机化区域 = 后缀之前的连续 'X'，长度映射前后不变，据此算回写长度。
        // 几何信息与是否映射无关（重入时也要能就地随机化原模板），所以先算。
        const size_t length = strnlen(path_template, PATH_MAX);
        size_t suffix = suffix_length > 0 ? static_cast<size_t>(suffix_length) : 0;
        if (suffix > length) {
            suffix = 0;
        }
        size_t cursor = length - suffix;
        while (cursor > 0 && path_template[cursor - 1] == 'X') {
            --cursor;
        }
        // placeholders_ 只是连续 'X' 的个数（mkstemps 的后缀不能被随机化）；
        // tail_ 含后缀，用于把整段等长拷回调用方缓冲。
        placeholders_ = length - suffix - cursor;
        tail_ = placeholders_ + suffix;

        if (g_template_scratch.in_use) {
            // 重入（极少见：libc 回调里的信号处理）。放弃映射，直接用原模板。
            return;
        }
        g_template_scratch.in_use = true;
        owns_scratch_ = true;
        buffer_ = g_template_scratch.buffer;
        mapped_ = apply_redirect_into(path_template, buffer_, PATH_MAX) == buffer_;
    }

    TemplatePath(const TemplatePath &) = delete;
    TemplatePath &operator=(const TemplatePath &) = delete;

    ~TemplatePath() {
        if (owns_scratch_) {
            g_template_scratch.in_use = false;
        }
    }

    // 传给 libc 的模板：命中映射时是真实路径，否则仍是调用方缓冲。
    char *call_path() { return mapped_ ? buffer_ : original_; }

    // 占位符（连续 'X'）在 call_path() 里的起始下标与个数；不可用时返回 false。
    bool placeholder_offset(size_t *offset, size_t *count) const {
        if (placeholders_ == 0 || count == nullptr) {
            return false;
        }
        const char *path = mapped_ ? buffer_ : original_;
        if (path == nullptr) {
            return false;
        }
        const size_t length = strnlen(path, PATH_MAX);
        if (tail_ > length || placeholders_ > tail_) {
            return false;
        }
        if (offset != nullptr) {
            *offset = length - tail_;
        }
        *count = placeholders_;
        return true;
    }

    // libc 已经把随机字符写进 call_path()，把尾部等长同步回调用方缓冲。
    void commit() const {
        if (!mapped_ || original_ == nullptr || buffer_ == nullptr || tail_ == 0) {
            return;
        }
        const size_t original_length = strnlen(original_, PATH_MAX);
        const size_t mapped_length = strnlen(buffer_, PATH_MAX);
        if (tail_ > original_length || tail_ > mapped_length) {
            return;
        }
        memcpy(original_ + original_length - tail_,
               buffer_ + mapped_length - tail_, tail_);
    }

private:
    char *original_ = nullptr;
    bool mapped_ = false;
    bool owns_scratch_ = false;
    size_t tail_ = kMinPlaceholders;
    size_t placeholders_ = kMinPlaceholders;
    char *buffer_ = nullptr;
};

// 没有 trampoline 时的随机来源：clock_gettime + pid + 本线程地址。
// 不用 rand()/random()——它们内部有锁，而这里可能在 vfork 子进程里执行。
unsigned next_random() {
    struct timespec now{};
    syscall(__NR_clock_gettime, CLOCK_MONOTONIC, &now);
    static thread_local unsigned long long state = 0;
    if (state == 0) {
        state = static_cast<unsigned long long>(now.tv_sec) * 1000000007ull ^
                static_cast<unsigned long long>(now.tv_nsec) ^
                (static_cast<unsigned long long>(getpid()) << 32) ^
                static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&state));
        if (state == 0) {
            state = 0x9E3779B97F4A7C15ull;
        }
    }
    // xorshift64
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return static_cast<unsigned>(state >> 32);
}

void randomize_placeholders(char *path, size_t offset, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        path[offset + i] = kTempAlphabet[next_random() % (sizeof(kTempAlphabet) - 1)];
    }
}

// 无 trampoline 时的 mkstemp/mkostemp/mkstemps/mkostemps 降级实现。
//
// 不再返回 ENOSYS：临时文件的创建遍布 Unity/il2cpp、解压、广告 SDK，失败会让上层
// 直接崩在后续的 open 上。这里只用裸 syscall，语义与 bionic 保持一致。
int create_temp_file(char *path_template, int suffix_length, int flags) {
    if (path_template == nullptr) {
        errno = EINVAL;
        return -1;
    }
    TemplatePath path(path_template, suffix_length);
    char *templ = path.call_path();
    size_t offset = 0;
    size_t count = 0;
    if (!path.placeholder_offset(&offset, &count) || count < kMinPlaceholders) {
        errno = EINVAL;
        return -1;
    }
    for (int attempt = 0; attempt < kAttempts; ++attempt) {
        randomize_placeholders(templ, offset, count);
        const int fd = sys_openat(AT_FDCWD, templ,
                                  flags | O_CREAT | O_EXCL, 0600);
        if (fd >= 0) {
            path.commit();
            return fd;
        }
        if (errno != EEXIST) {
            return -1;
        }
    }
    errno = EEXIST;
    return -1;
}

// 无 trampoline 时的 mkdtemp 降级实现。
char *create_temp_directory(char *path_template) {
    if (path_template == nullptr) {
        errno = EINVAL;
        return nullptr;
    }
    TemplatePath path(path_template, 0);
    char *templ = path.call_path();
    size_t offset = 0;
    size_t count = 0;
    if (!path.placeholder_offset(&offset, &count) || count < kMinPlaceholders) {
        errno = EINVAL;
        return nullptr;
    }
    for (int attempt = 0; attempt < kAttempts; ++attempt) {
        randomize_placeholders(templ, offset, count);
        if (sys_mkdirat(AT_FDCWD, templ, 0700) == 0) {
            path.commit();
            return path_template;
        }
        if (errno != EEXIST) {
            return nullptr;
        }
    }
    errno = EEXIST;
    return nullptr;
}

// 无 trampoline 时的 mktemp 降级实现：生成一个当前不存在的名字，不创建任何东西。
char *generate_temp_name(char *path_template) {
    if (path_template == nullptr) {
        errno = EINVAL;
        return nullptr;
    }
    TemplatePath path(path_template, 0);
    char *templ = path.call_path();
    size_t offset = 0;
    size_t count = 0;
    if (!path.placeholder_offset(&offset, &count) || count < kMinPlaceholders) {
        errno = EINVAL;
        return nullptr;
    }
    for (int attempt = 0; attempt < kAttempts; ++attempt) {
        randomize_placeholders(templ, offset, count);
        struct stat info{};
        if (sys_fstatat(AT_FDCWD, templ, &info, AT_SYMLINK_NOFOLLOW) != 0) {
            if (errno == ENOENT) {
                path.commit();
                return path_template;
            }
            return nullptr;
        }
    }
    errno = EEXIST;
    return nullptr;
}

}  // namespace

int hooked_mkstemp(char *path_template) {
    // mkstemp 与 mkstemp64 在 bionic 上是同一个地址（__strong_alias），安装器按
    // 地址去重后只会发布其中一个槽；两者都查一次，避免拿到空 trampoline 降级。
    auto original = g_mkstemp.get();
    if (original == nullptr) {
        original = g_mkstemp64.get();
    }
    if (original == nullptr) {
        return create_temp_file(path_template, 0, O_RDWR);
    }
    TemplatePath path(path_template, 0);
    const int fd = original(path.call_path());
    path.commit();
    return fd;
}

int hooked_mkostemp(char *path_template, int flags) {
    auto original = g_mkostemp.get();
    if (original == nullptr) {
        original = g_mkostemp64.get();
    }
    if (original == nullptr) {
        return create_temp_file(path_template, 0, flags);
    }
    TemplatePath path(path_template, 0);
    const int fd = original(path.call_path(), flags);
    path.commit();
    return fd;
}

int hooked_mkstemps(char *path_template, int suffix_length) {
    auto original = g_mkstemps.get();
    if (original == nullptr) {
        original = g_mkstemps64.get();
    }
    if (original == nullptr) {
        return create_temp_file(path_template, suffix_length, O_RDWR);
    }
    TemplatePath path(path_template, suffix_length);
    const int fd = original(path.call_path(), suffix_length);
    path.commit();
    return fd;
}

int hooked_mkostemps(char *path_template, int suffix_length, int flags) {
    auto original = g_mkostemps.get();
    if (original == nullptr) {
        original = g_mkostemps64.get();
    }
    if (original == nullptr) {
        return create_temp_file(path_template, suffix_length, flags);
    }
    TemplatePath path(path_template, suffix_length);
    const int fd = original(path.call_path(), suffix_length, flags);
    path.commit();
    return fd;
}

char *hooked_mkdtemp(char *path_template) {
    auto original = g_mkdtemp.get();
    if (original == nullptr) {
        return create_temp_directory(path_template);
    }
    TemplatePath path(path_template, 0);
    char *result = original(path.call_path());
    const bool created = result != nullptr;
    path.commit();
    if (!created) {
        return nullptr;
    }
    // libc 的契约是返回传入的模板指针（已就地随机化）。call_path() 命中映射时
    // 指向线程局部缓冲，绝不能把它返回出去 —— 调用方会立刻拿它去 open/strlen。
    return path_template;
}

char *hooked_mktemp(char *path_template) {
    auto original = g_mktemp.get();
    if (original == nullptr) {
        return generate_temp_name(path_template);
    }
    TemplatePath path(path_template, 0);
    char *result = original(path.call_path());
    const bool created = result != nullptr;
    path.commit();
    if (!created) {
        return nullptr;
    }
    return path_template;
}

}  // namespace box::io
