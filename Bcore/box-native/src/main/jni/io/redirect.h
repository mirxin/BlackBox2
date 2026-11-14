#ifndef BOX_IO_REDIRECT_H
#define BOX_IO_REDIRECT_H

#include <fcntl.h>
#include <limits.h>
#include <stddef.h>

#include <string>

namespace box::io {

// guest 认为自己在 /data/data、/sdcard 等标准位置，真实数据在 *_prefix 下。
// 配置发布后只读；读方只取快照指针，旧快照永不释放（vfork 子进程可能仍在读）。
void set_redirect_user_id(int user_id);
void set_internal_directory_prefix(const char *prefix);
void set_external_directory_prefix(const char *prefix);
void set_host_package_name(const char *package);
// 本进程虚拟号，来自 link 的 clientconfig，execve 时写进子进程的 BOX_VPID。
void set_vpid(int vpid);
int redirect_vpid();

// 无堆分配、无加锁的只读快照，vfork 子进程可安全读取。
struct RedirectSnapshot {
    int user_id;
    int vpid;
    char internal_prefix[PATH_MAX];
    char external_prefix[PATH_MAX];
    char host_package[256];
};

const RedirectSnapshot *redirect_snapshot();
void refresh_redirect_snapshot();

// 命中写 storage 返回其内容，否则返回原指针。会 malloc，**不能在 vfork 子进程里用**。
const char *apply_redirect(const char *path, std::string &storage);

// vfork 安全：结果放线程局部槽池，零分配零加锁，每次调用占一个新槽。
// 槽位只有 8 个，指针要跨深层 libc 调用长期保存时（如 realpath）须改用 std::string 版。
const char *apply_redirect_buf(const char *path);

// dirfd 相关调用（openat/fstatat/...）的路径解析结果。
struct AtPathView {
    int dirfd = AT_FDCWD;
    const char *original = nullptr;
    const char *mapped = nullptr;

    const char *path() const { return mapped != nullptr ? mapped : original; }
};

AtPathView redirect_at_path_buf(int dirfd, const char *pathname);

// 只使用调用方缓冲，可在 vfork 子进程中安全调用。
const char *apply_redirect_into(const char *path, char *out, size_t out_size);
const char *reverse_redirect_into(const char *path, char *out, size_t out_size);
bool is_virtual_path(const char *path);

}  // namespace box::io

#endif  // BOX_IO_REDIRECT_H
