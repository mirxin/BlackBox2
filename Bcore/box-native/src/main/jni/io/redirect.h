#ifndef BOX_IO_REDIRECT_H
#define BOX_IO_REDIRECT_H

#include <fcntl.h>
#include <limits.h>
#include <string>

namespace box::io {

// 路径重定向配置。guest 认为自己在 /data/data、/sdcard 等标准位置，
// 实际数据存放在 internal_prefix / external_prefix 下。
//
// 配置由 JNI 线程写入、被任意 hook 线程读取：发布后只读，读方拿快照指针。
// execve 运行在 vfork 子进程里，那里只能“原子读快照 + 栈缓冲 + 裸 syscall”；
// 堆分配、互斥锁、日志会与父进程线程竞争，表现为 errno 被写坏
// （0x38358300 -> IOException: Cannot execute ... error=943031040）。
// 宿主包私有目录必须保持真实路径，因为虚拟根就坐落在宿主数据目录之下。
void set_redirect_user_id(int user_id);
void set_internal_directory_prefix(const char *prefix);
void set_external_directory_prefix(const char *prefix);
void set_host_package_name(const char *package);

// 无堆分配的只读快照，供 execve 的 vfork 子进程使用。
struct RedirectSnapshot {
    int user_id;
    char internal_prefix[PATH_MAX];
    char external_prefix[PATH_MAX];
    char host_package[256];
};

const RedirectSnapshot *redirect_snapshot();
void refresh_redirect_snapshot();

bool map_redirect_path(const char *path, std::string &storage);
const char *apply_redirect(const char *path, std::string &storage);
bool is_virtual_path(const char *path);
bool reverse_redirect(const char *path, std::string &storage);

struct AtPath {
    int dirfd = AT_FDCWD;
    const char *original = nullptr;
    bool redirected = false;
    std::string storage;

    const char *path() const { return storage.empty() ? original : storage.c_str(); }
};

AtPath redirect_at_path(int dirfd, const char *pathname);

// 以下 *_into 版本只使用调用方提供的栈缓冲，可在 vfork 子进程中安全调用。
bool map_redirect_path_into(const char *path, char *out, size_t out_size);
const char *apply_redirect_into(const char *path, char *out, size_t out_size);
const char *reverse_redirect_into(const char *path, char *out, size_t out_size);
bool is_virtual_path_fast(const char *path);

}  // namespace box::io

#endif  // BOX_IO_REDIRECT_H
