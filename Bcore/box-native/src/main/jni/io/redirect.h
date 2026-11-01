#ifndef BOX_IO_REDIRECT_H
#define BOX_IO_REDIRECT_H

#include <fcntl.h>
#include <limits.h>

#include <string>

namespace box::io {

// 路径重定向配置：guest 认为自己在 /data/data、/sdcard 等标准位置，实际数据
// 存放在 internal_prefix / external_prefix 下。
//
// 配置由 JNI 线程写入，被任意 hook 线程读取：发布后只读，读方只取快照指针。
// execve 运行在 vfork 子进程中，那里只能做“原子读快照 + 栈缓冲 + 裸 syscall”；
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

// 把 guest 路径映射到真实路径；命中时写 storage 并返回其内容，否则返回原指针。
//
// 注意：storage 是 std::string，命中长路径时会 malloc。**不能在 vfork 子进程里用**
// （posix_spawn 的子进程会调 open/openat 做文件动作，那时父进程的其它线程还活着，
// 分配器锁可能被它们持有 → 死锁或堆损坏）。vfork 场景请用下面的 *_buf 版本。
const char *apply_redirect(const char *path, std::string &storage);

// vfork 安全版本：结果放在线程局部缓冲池里，全程零分配、零加锁。
// 每次调用占一个新槽，因此 renameat 这类一次解析两条路径的函数也安全。
// 注意：槽位有限（8 个），深层 libc 重入会绕回旧槽。凡是需要把路径指针
// 跨过一次可能大量重入的 libc 调用长期保存的场景（例如 realpath），
// 请改用上面的 std::string 版本。
const char *apply_redirect_buf(const char *path);

// dirfd 相关调用（openat/fstatat/...）的路径解析结果。
struct AtPath {
    int dirfd = AT_FDCWD;
    const char *original = nullptr;
    std::string storage;

    // 映射后的绝对路径；未改写时就是原始 pathname。
    const char *path() const { return storage.empty() ? original : storage.c_str(); }
};

AtPath redirect_at_path(int dirfd, const char *pathname);

// vfork 安全版本：与 redirect_at_path 语义一致，但结果指向线程局部缓冲池，
// 有效范围与 apply_redirect_buf 相同（见上方注释）。
struct AtPathView {
    int dirfd = AT_FDCWD;
    const char *original = nullptr;
    const char *mapped = nullptr;

    const char *path() const { return mapped != nullptr ? mapped : original; }
};

AtPathView redirect_at_path_buf(int dirfd, const char *pathname);

// 以下 *_into 版本只使用调用方提供的栈缓冲，可在 vfork 子进程中安全调用。
const char *apply_redirect_into(const char *path, char *out, size_t out_size);
const char *reverse_redirect_into(const char *path, char *out, size_t out_size);
bool is_virtual_path(const char *path);

}  // namespace box::io

#endif  // BOX_IO_REDIRECT_H
