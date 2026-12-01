#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include "common/syscall_util.h"
#include "io/io.h"

// 模板必须一开始就是虚拟路径；真实路径更长，故放线程局部，返回前只等长拷回随机化尾部。
namespace box {
namespace {

constexpr size_t kMinPlaceholders = 6;
constexpr int kAttempts = 100;
constexpr char kTempAlphabet[] =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";

// 线程局部：hook 线程栈可能很小。重入时透传原模板。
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

        const size_t length = strnlen(path_template, PATH_MAX);
        size_t suffix = suffix_length > 0 ? static_cast<size_t>(suffix_length) : 0;
        if (suffix > length) {
            suffix = 0;
        }
        size_t cursor = length - suffix;
        while (cursor > 0 && path_template[cursor - 1] == 'X') {
            --cursor;
        }
        placeholders_ = length - suffix - cursor;
        tail_ = placeholders_ + suffix;

        if (g_template_scratch.in_use) {
            return;
        }
        g_template_scratch.in_use = true;
        owns_scratch_ = true;
        buffer_ = g_template_scratch.buffer;
        mapped_ = Io::apply_redirect_into(path_template, buffer_, PATH_MAX) == buffer_;
    }

    TemplatePath(const TemplatePath &) = delete;
    TemplatePath &operator=(const TemplatePath &) = delete;

    ~TemplatePath() {
        if (owns_scratch_) {
            g_template_scratch.in_use = false;
        }
    }

    char *call_path() { return mapped_ ? buffer_ : original_; }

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

    void commit() const {
        if (!mapped_ || original_ == nullptr || buffer_ == nullptr || tail_ == 0) {
            return;
        }
        const size_t original_length = strnlen(original_, PATH_MAX);
        const size_t mapped_length = strnlen(buffer_, PATH_MAX);
        if (tail_ > original_length || tail_ > mapped_length) {
            return;
        }
        memcpy(original_ + original_length - tail_, buffer_ + mapped_length - tail_, tail_);
    }

private:
    char *original_ = nullptr;
    bool mapped_ = false;
    bool owns_scratch_ = false;
    size_t tail_ = kMinPlaceholders;
    size_t placeholders_ = kMinPlaceholders;
    char *buffer_ = nullptr;
};

// xorshift64：rand() 内部取锁，这里可能是 vfork 子进程。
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

// *64 与基础符号同址，安装器只发布其中一个，两个槽都查。
int Io::hooked_mkstemp(char *path_template) {
    MkstempFunc original = reinterpret_cast<MkstempFunc>(Hook::slot_get2(g_mkstemp, g_mkstemp64));
    if (original == nullptr) {
        return create_temp_file(path_template, 0, O_RDWR);
    }
    TemplatePath path(path_template, 0);
    const int fd = original(path.call_path());
    path.commit();
    return fd;
}

int Io::hooked_mkostemp(char *path_template, int flags) {
    MkostempFunc original =
            reinterpret_cast<MkostempFunc>(Hook::slot_get2(g_mkostemp, g_mkostemp64));
    if (original == nullptr) {
        return create_temp_file(path_template, 0, flags);
    }
    TemplatePath path(path_template, 0);
    const int fd = original(path.call_path(), flags);
    path.commit();
    return fd;
}

int Io::hooked_mkstemps(char *path_template, int suffix_length) {
    MkstempsFunc original =
            reinterpret_cast<MkstempsFunc>(Hook::slot_get2(g_mkstemps, g_mkstemps64));
    if (original == nullptr) {
        return create_temp_file(path_template, suffix_length, O_RDWR);
    }
    TemplatePath path(path_template, suffix_length);
    const int fd = original(path.call_path(), suffix_length);
    path.commit();
    return fd;
}

int Io::hooked_mkostemps(char *path_template, int suffix_length, int flags) {
    MkostempsFunc original =
            reinterpret_cast<MkostempsFunc>(Hook::slot_get2(g_mkostemps, g_mkostemps64));
    if (original == nullptr) {
        return create_temp_file(path_template, suffix_length, flags);
    }
    TemplatePath path(path_template, suffix_length);
    const int fd = original(path.call_path(), suffix_length, flags);
    path.commit();
    return fd;
}

char *Io::hooked_mkdtemp(char *path_template) {
    MkdtempFunc original = reinterpret_cast<MkdtempFunc>(Hook::slot_get(g_mkdtemp));
    if (original == nullptr) {
        return create_temp_directory(path_template);
    }
    TemplatePath path(path_template, 0);
    const bool created = original(path.call_path()) != nullptr;
    path.commit();
    return created ? path_template : nullptr;
}

char *Io::hooked_mktemp(char *path_template) {
    MktempFunc original = reinterpret_cast<MktempFunc>(Hook::slot_get(g_mktemp));
    if (original == nullptr) {
        return generate_temp_name(path_template);
    }
    TemplatePath path(path_template, 0);
    const bool created = original(path.call_path()) != nullptr;
    path.commit();
    return created ? path_template : nullptr;
}

}  // namespace box
