#ifndef BOX_IO_REDIRECT_H
#define BOX_IO_REDIRECT_H

#include <fcntl.h>
#include <limits.h>
#include <stddef.h>

#include <string>

namespace box::io {

// 路径重定向配置：guest 认为自己在 /data/data、/sdcard 等标准位置，真实数据在
// internal_prefix / external_prefix 下。JNI 线程写、任意 hook 线程读：发布后只读，
// 读方只取快照指针；旧快照不释放，vfork 子进程可能仍在读它。
void set_redirect_user_id(int user_id);
void set_internal_directory_prefix(const char *prefix);
void set_external_directory_prefix(const char *prefix);
void set_host_package_name(const char *package);
// 本进程所属的虚拟进程槽位号。它不是路径重定向参数，但和上面几项一起从 link 的
// clientconfig 下发；execve 时要把这个值写进子进程的唯一引导变量 BOX_VPID。
void set_vpid(int vpid);
int redirect_vpid();

// 无堆分配、无加锁的只读快照，供 vfork 子进程使用。
struct RedirectSnapshot {
    int user_id;
    int vpid;
    char internal_prefix[PATH_MAX];
    char external_prefix[PATH_MAX];
    char host_package[256];
};

const RedirectSnapshot *redirect_snapshot();
void refresh_redirect_snapshot();

// 把 guest 路径映射到真实路径；命中时写 storage 并返回其内容，否则返回原指针。
// storage 是 std::string，命中长路径会 malloc，**不能在 vfork 子进程里用**。
const char *apply_redirect(const char *path, std::string &storage);

// vfork 安全版本：结果放线程局部槽池，全程零分配、零加锁。每次调用占一个新槽，所以
// renameat 这类一次解析两条路径的调用也安全。槽位只有 8 个，路径指针要跨一次深层
// libc 调用长期保存时（如 realpath）必须改用 std::string 版本。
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

// vfork 安全版本：语义与 redirect_at_path 一致，结果指向线程局部槽池。
struct AtPathView {
    int dirfd = AT_FDCWD;
    const char *original = nullptr;
    const char *mapped = nullptr;

    const char *path() const { return mapped != nullptr ? mapped : original; }
};

AtPathView redirect_at_path_buf(int dirfd, const char *pathname);

// 以下函数只使用调用方提供的缓冲，可在 vfork 子进程中安全调用。
const char *apply_redirect_into(const char *path, char *out, size_t out_size);
const char *reverse_redirect_into(const char *path, char *out, size_t out_size);
bool is_virtual_path(const char *path);

}  // namespace box::io

#endif  // BOX_IO_REDIRECT_H
