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
    // 宿主包名。宿主自身的私有目录（/data/data/<host>、
    // /data/user[_de]/<uid>/<host>）必须保持真实路径：虚拟根就坐落在宿主数据目录
    // 之下，而 framework / 系统库会绕过 Java 层直接用 libc 打开这些真实路径。
    // 例如 libEGL 的 shader cache 目录由 Java 用裸 mkdir 创建在真实路径上，
    // 若在这里被重定向进虚拟树，就会因为虚拟侧不存在同名目录而报 ENOENT。
    std::string host_package;
};

void set_redirect_user_id(int user_id);
void set_internal_directory_prefix(const char *prefix);
void set_external_directory_prefix(const char *prefix);
void set_host_package_name(const char *package_name);

// 返回配置的一份线程安全快照。
RedirectConfig snapshot_redirect_config();

// 判断路径是否需要重定向；需要时把映射结果写入 mapped 并返回 true。
// 只做规则映射，不做归一化。
bool map_redirect_path(const char *path, std::string &mapped);

// 计算最终下发给内核的路径：
//   - 相对路径先基于 cwd 解析成绝对路径再判断（cwd 也参与虚拟化）；
//   - 发生重定向时返回 storage.c_str()（调用者保证 storage 存活）；
//   - 无需重定向时返回原 path。
const char *apply_redirect(const char *path, std::string &storage);

// 路径是否已经位于内部/外部虚拟根之下（用于识别“访客文件”）。
// apply_redirect 对已经是虚拟路径的输入会原样返回，此时需要靠本函数判断归属。
bool is_virtual_path(const char *path);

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

// 反向映射：把虚拟根下的路径还原成上层可见的逻辑路径。
// 只做“剥掉虚拟根”，因此 /data/data、/data/user/<uid>、/sdcard、
// /storage/emulated/<uid> 都会归一到同一族可再次重定向的路径，往返一致。
// 不在虚拟根下时返回原 path；命中时返回 storage.c_str()。
const char *reverse_redirect(const char *path, std::string &storage);

}  // namespace box::io

#endif  // BOX_IO_REDIRECT_H
