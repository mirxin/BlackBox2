#include <errno.h>
#include <limits.h>
#include <string.h>

#include "io_hooks.h"
#include "io_state.h"
#include "redirect.h"
#include "syscall_util.h"

// 临时名字模板。
//
// libc 在 O_EXCL/EEXIST 冲突时会反复重试同一个模板串，模板必须一开始就是虚拟
// 路径，否则生成的文件会落到真实 /data/data 或 /sdcard 下。映射后的真实路径与
// 虚拟路径长度不同，调用方缓冲只保证装得下原模板，所以真实路径只放栈上，
// 返回前再把被随机化的尾部等长拷回原模板。
namespace box::io {
namespace {

// libc 要求模板尾部至少有这么多连续 'X'（见 mktemp.c 的 MIN_X）。
constexpr size_t kMinPlaceholders = 6;

class TemplatePath {
public:
    TemplatePath(char *path_template, int suffix_length) : original_(path_template) {
        if (path_template == nullptr) {
            return;
        }
        // 随机化区域 = 后缀之前的连续 'X'，长度映射前后不变，据此算回写长度。
        const size_t length = strnlen(path_template, PATH_MAX);
        size_t suffix = suffix_length > 0 ? static_cast<size_t>(suffix_length) : 0;
        if (suffix > length) {
            suffix = 0;
        }
        size_t cursor = length - suffix;
        while (cursor > 0 && path_template[cursor - 1] == 'X') {
            --cursor;
        }
        tail_ = (length - cursor) + suffix;
        mapped_ = apply_redirect_into(path_template, buffer_, sizeof(buffer_)) == buffer_;
    }

    // 传给 libc 的模板：命中映射时是真实路径，否则仍是调用方缓冲。
    char *call_path() { return mapped_ ? buffer_ : original_; }

    // libc 已经把随机字符写进 call_path()，把尾部等长同步回调用方缓冲。
    void commit() const {
        if (!mapped_ || original_ == nullptr || tail_ == 0) {
            return;
        }
        const size_t original_length = strlen(original_);
        const size_t mapped_length = strlen(buffer_);
        if (tail_ > original_length || tail_ > mapped_length) {
            return;
        }
        memcpy(original_ + original_length - tail_,
               buffer_ + mapped_length - tail_, tail_);
    }

private:
    char *original_ = nullptr;
    bool mapped_ = false;
    size_t tail_ = kMinPlaceholders;
    char buffer_[PATH_MAX];
};

}  // namespace

int hooked_mkstemp(char *path_template) {
    auto original = g_mkstemp.get();
    if (original == nullptr) {
        return unsupported();
    }
    TemplatePath path(path_template, 0);
    const int fd = original(path.call_path());
    path.commit();
    return fd;
}

int hooked_mkostemp(char *path_template, int flags) {
    auto original = g_mkostemp.get();
    if (original == nullptr) {
        return unsupported();
    }
    TemplatePath path(path_template, 0);
    const int fd = original(path.call_path(), flags);
    path.commit();
    return fd;
}

int hooked_mkstemps(char *path_template, int suffix_length) {
    auto original = g_mkstemps.get();
    if (original == nullptr) {
        return unsupported();
    }
    TemplatePath path(path_template, suffix_length);
    const int fd = original(path.call_path(), suffix_length);
    path.commit();
    return fd;
}

int hooked_mkostemps(char *path_template, int suffix_length, int flags) {
    auto original = g_mkostemps.get();
    if (original == nullptr) {
        return unsupported();
    }
    TemplatePath path(path_template, suffix_length);
    const int fd = original(path.call_path(), suffix_length, flags);
    path.commit();
    return fd;
}

char *hooked_mkdtemp(char *path_template) {
    auto original = g_mkdtemp.get();
    if (original == nullptr) {
        errno = ENOSYS;
        return nullptr;
    }
    TemplatePath path(path_template, 0);
    char *result = original(path.call_path());
    path.commit();
    return result;
}

char *hooked_mktemp(char *path_template) {
    auto original = g_mktemp.get();
    if (original == nullptr) {
        errno = ENOSYS;
        return nullptr;
    }
    TemplatePath path(path_template, 0);
    char *result = original(path.call_path());
    path.commit();
    return result;
}

}  // namespace box::io
