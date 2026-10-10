#include "path_util.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <vector>

namespace box::io {

std::string normalize_path(const std::string &raw) {
    if (raw.empty()) {
        return raw;
    }

    std::vector<std::string> parts;
    for (size_t i = 0; i < raw.size();) {
        while (i < raw.size() && raw[i] == '/') {
            ++i;
        }
        if (i >= raw.size()) {
            break;
        }
        const size_t start = i;
        while (i < raw.size() && raw[i] != '/') {
            ++i;
        }
        std::string part = raw.substr(start, i - start);
        if (part == ".") {
            continue;
        }
        if (part == "..") {
            if (!parts.empty()) {
                parts.pop_back();
            }
            continue;
        }
        parts.push_back(std::move(part));
    }

    if (parts.empty()) {
        return (raw[0] == '/') ? std::string("/") : std::string();
    }

    const bool absolute = raw[0] == '/';
    std::string normalized;
    if (absolute) {
        normalized.push_back('/');
    }
    for (size_t i = 0; i < parts.size(); ++i) {
        // 绝对路径的根 '/' 已经写入了，这里只负责各段之间的分隔符。
        if (i > 0) {
            normalized += "/";
        }
        normalized += parts[i];
    }
    return normalized;
}

std::string resolve_at_path(int dirfd, const char *pathname) {
    if (pathname == nullptr) {
        return std::string();
    }
    if (pathname[0] == '/') {
        return std::string(pathname);
    }

    std::string base;
    if (dirfd == AT_FDCWD) {
        char cwd[PATH_MAX];
        if (getcwd(cwd, sizeof(cwd)) == nullptr) {
            return std::string();
        }
        base.assign(cwd);
    } else {
        char proc[64];
        snprintf(proc, sizeof(proc), "/proc/self/fd/%d", dirfd);
        char link[PATH_MAX];
        const ssize_t n = readlink(proc, link, sizeof(link) - 1);
        if (n <= 0) {
            return std::string();
        }
        link[n] = '\0';
        base.assign(link, static_cast<size_t>(n));
    }

    if (!base.empty() && base.back() != '/') {
        base += "/";
    }
    base += pathname;
    return base;
}

int open_flags_from_fopen_mode(const char *mode) {
    if (mode == nullptr || mode[0] == '\0') {
        return O_RDONLY;
    }
    const bool plus = strchr(mode, '+') != nullptr;
    switch (mode[0]) {
        case 'r':
            return plus ? O_RDWR : O_RDONLY;
        case 'w':
            return (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_TRUNC;
        case 'a':
            return (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_APPEND;
        default:
            return O_RDONLY;
    }
}

char *fallback_realpath(const char *path, char *resolved) {
    if (path == nullptr) {
        errno = EINVAL;
        return nullptr;
    }

    std::string absolute;
    if (path[0] == '/') {
        absolute.assign(path);
    } else {
        char cwd[PATH_MAX];
        if (getcwd(cwd, sizeof(cwd)) == nullptr) {
            return nullptr;
        }
        absolute.assign(cwd);
        absolute += "/";
        absolute += path;
    }

    absolute = normalize_path(absolute);
    if (absolute.empty()) {
        errno = ENOENT;
        return nullptr;
    }

    // realpath 的输出缓冲区契约是 PATH_MAX；比 PATH_MAX 还长的结果必须报错，
    // 而不是 strcpy 写穿调用者的缓冲区（堆/栈越界会在之后某次 free 上表现为
    // "invalid chunk state when deallocating"）。
    if (absolute.size() >= PATH_MAX) {
        errno = ENAMETOOLONG;
        return nullptr;
    }

    if (resolved != nullptr) {
        return strcpy(resolved, absolute.c_str());
    }
    return strdup(absolute.c_str());
}

}  // namespace box::io
