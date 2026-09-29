#ifndef BOX_IO_REDIRECT_H
#define BOX_IO_REDIRECT_H

#include <fcntl.h>

#include <string>

// 虚拟化重定向配置与规则。
//
// 线程安全：配置由 JNI 线程写入、被任意业务线程在 hook 中读取，
// 因此内部用互斥锁保护，读方通过 snapshot 拿到一份拷贝后再计算。
namespace box::io {

struct RedirectConfig {
    int user_id = 0;
    std::string internal_prefix;  // 内部存储虚拟根，例如 /data/.../virtual/
    std::string external_prefix;  // 外部存储虚拟根
};

void set_redirect_user_id(int user_id);
void set_internal_directory_prefix(const char *prefix);
void set_external_directory_prefix(const char *prefix);

// 返回配置的一份线程安全快照。
RedirectConfig snapshot_redirect_config();

// 判断路径是否需要重定向；需要时把映射结果写入 mapped 并返回 true。
// 只做规则映射，不做归一化。
bool map_redirect_path(const char *path, std::string &mapped);

// 计算最终下发给内核的路径：
//   - 发生重定向时返回 storage.c_str()（调用者保证 storage 存活）；
//   - 无需重定向时返回原 path。
const char *apply_redirect(const char *path, std::string &storage);

// *at 系列函数（openat/fstatat/...）的路径解析结果。
// 未命中重定向时保留原始 dirfd + pathname，避免破坏相对路径语义；
// 命中重定向时改为以 AT_FDCWD 为基准的绝对路径。
struct AtPath {
    int dirfd = AT_FDCWD;
    const char *original = nullptr;
    bool redirected = false;
    std::string storage;

    const char *path() const { return redirected ? storage.c_str() : original; }
};

AtPath redirect_at_path(int dirfd, const char *pathname);

}  // namespace box::io

#endif  // BOX_IO_REDIRECT_H
