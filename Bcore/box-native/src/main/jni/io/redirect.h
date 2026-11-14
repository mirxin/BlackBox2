#ifndef BOX_IO_REDIRECT_H
#define BOX_IO_REDIRECT_H

#include <fcntl.h>
#include <limits.h>
#include <stddef.h>

#include <string>

namespace box::io {

void set_redirect_user_id(int user_id);
void set_internal_directory_prefix(const char *prefix);
void set_external_directory_prefix(const char *prefix);
void set_host_package_name(const char *package);
// 本进程虚拟号（来自 link 的 clientconfig），execve 时写进子进程的 BOX_VPID。
void set_vpid(int vpid);
int redirect_vpid();

struct RedirectSnapshot {
    int user_id;
    int vpid;
    char internal_prefix[PATH_MAX];
    char external_prefix[PATH_MAX];
    char host_package[256];
};

const RedirectSnapshot *redirect_snapshot();
void refresh_redirect_snapshot();

// 命中写 storage 并返回其内容。会 malloc，**不能在 vfork 子进程里用**。
const char *apply_redirect(const char *path, std::string &storage);

// vfork 安全：线程局部槽池，零分配零加锁；槽位只 8 个且会被覆盖，跨深层调用长期保存须用 std::string 版。
const char *apply_redirect_buf(const char *path);

struct AtPathView {
    int dirfd = AT_FDCWD;
    const char *original = nullptr;
    const char *mapped = nullptr;

    const char *path() const { return mapped != nullptr ? mapped : original; }
};

AtPathView redirect_at_path_buf(int dirfd, const char *pathname);

const char *apply_redirect_into(const char *path, char *out, size_t out_size);
const char *reverse_redirect_into(const char *path, char *out, size_t out_size);
bool is_virtual_path(const char *path);

}  // namespace box::io

#endif  // BOX_IO_REDIRECT_H
