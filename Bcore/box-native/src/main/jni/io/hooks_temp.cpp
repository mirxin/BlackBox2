#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include "hook_call.h"
#include "io_hooks.h"
#include "io_state.h"
#include "redirect.h"
#include "syscall_util.h"

// 临时名字模板。
//
// libc 会反复重试同一个模板串，模板必须一开始就是虚拟路径，否则文件会落在真实
// /data/data 或 /sdcard 下。映射后的真实路径与模板不等长，而调用方缓冲只装得下
// 原模板，所以真实路径放在线程局部缓冲里，返回前只把随机化的尾部等长拷回。
namespace box::io {
namespace {

// libc 要求模板尾部至少有这么多连续 'X'（bionic mktemp.c 的 MIN_X）。
constexpr size_t kMinPlaceholders = 6;
// 与 libc 一致的重试次数上限。
constexpr int kAttempts = 100;
// 与 libc 一致的候选字符集。
constexpr char kTempAlphabet[] =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";

// 映射后的模板放线程局部（hook 线程栈可能很小）；重入时放弃映射，透传原模板。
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

        // 随机化区域是后缀之前的连续 'X'；该长度在映射前后不变。
        const size_t length = strnlen(path_template, PATH_MAX);
        size_t suffix = suffix_length > 0 ? static_cast<size_t>(suffix_length) : 0;
        if (suffix > length) {
            suffix = 0;
        }
        size_t cursor = length - suffix;
        while (cursor > 0 && path_template[cursor - 1] == 'X') {
            --cursor;
        }
        // placeholders_ 是连续 'X' 的个数；tail_ 含后缀，用于整段等长回写。
        placeholders_ = length - suffix - cursor;
        tail_ = placeholders_ + suffix;

        if (g_template_scratch.in_use) {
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

    // 占位符在 call_path() 里的起始下标与个数。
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

    // libc 已把随机字符写进 call_path()，把尾部等长同步回调用方缓冲。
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

// 随机源：xorshift64，种子取时间 + pid + 线程地址。
// 不用 rand()/random()——它们内部取锁，而这里可能在 vfork 子进程里执行。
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

// 走 trampoline：随机化与创建交给 libc，这里只同步尾部。
template <typename Call>
int temp_file_via_original(char *path_template, int suffix_length, Call call) {
    TemplatePath path(path_template, suffix_length);
    const int fd = call(path.call_path());
    path.commit();
    return fd;
}

// 无 trampoline 时的 mkstemp 降级实现。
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
        const int fd = sys_openat(AT_FDCWD, templ, flags | O_CREAT | O_EXCL, 0600);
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

// *64 槽与基础符号在 arm64 上同地址，安装器去重后只发布其中一个，故两个都查。
int hooked_mkstemp(char *path_template) {
    auto original = pick_original(g_mkstemp, g_mkstemp64);
    if (original == nullptr) {
        return create_temp_file(path_template, 0, O_RDWR);
    }
    return temp_file_via_original(path_template, 0,
                                  [&](char *path) { return original(path); });
}

int hooked_mkostemp(char *path_template, int flags) {
    auto original = pick_original(g_mkostemp, g_mkostemp64);
    if (original == nullptr) {
        return create_temp_file(path_template, 0, flags);
    }
    return temp_file_via_original(
            path_template, 0, [&](char *path) { return original(path, flags); });
}

int hooked_mkstemps(char *path_template, int suffix_length) {
    auto original = pick_original(g_mkstemps, g_mkstemps64);
    if (original == nullptr) {
        return create_temp_file(path_template, suffix_length, O_RDWR);
    }
    return temp_file_via_original(path_template, suffix_length, [&](char *path) {
        return original(path, suffix_length);
    });
}

int hooked_mkostemps(char *path_template, int suffix_length, int flags) {
    auto original = pick_original(g_mkostemps, g_mkostemps64);
    if (original == nullptr) {
        return create_temp_file(path_template, suffix_length, flags);
    }
    return temp_file_via_original(path_template, suffix_length, [&](char *path) {
        return original(path, suffix_length, flags);
    });
}

// 契约要求返回传入的模板指针（已就地随机化），不能返回线程局部缓冲。
char *hooked_mkdtemp(char *path_template) {
    auto original = pick_original(g_mkdtemp);
    if (original == nullptr) {
        return create_temp_directory(path_template);
    }
    TemplatePath path(path_template, 0);
    const bool created = original(path.call_path()) != nullptr;
    path.commit();
    return created ? path_template : nullptr;
}

char *hooked_mktemp(char *path_template) {
    auto original = pick_original(g_mktemp);
    if (original == nullptr) {
        return generate_temp_name(path_template);
    }
    TemplatePath path(path_template, 0);
    const bool created = original(path.call_path()) != nullptr;
    path.commit();
    return created ? path_template : nullptr;
}

}  // namespace box::io
