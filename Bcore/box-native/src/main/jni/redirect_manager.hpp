#ifndef REDIRECT_MANAGER_HPP
#define REDIRECT_MANAGER_HPP

#include <string>
#include <vector>
#include <optional>

namespace PathManager {

class RedirectManager {
public:
    enum class RedirectType {
        NONE,
        DATA,
        STORAGE_EMULATED
    };

    struct RedirectResult {
        std::string normalized_path;
        RedirectType type;
        std::string prefix;
        bool is_redirected;
    };

    RedirectManager();
    ~RedirectManager() = default;

    // 主要接口：输入原始路径，返回重定向结果
    RedirectResult processPath(const std::string& path) const;

    // 设置前缀
    void setSdcardPrefix(const std::string& prefix);
    void setDataPrefix(const std::string& prefix);

    // 获取当前前缀
    std::string getSdcardPrefix() const;
    std::string getDataPrefix() const;

private:
    std::string sdcard_prefix_;// /storage/emulated/
    std::string data_prefix_;// /data/data /data/user /data/app
    int user_id;

    // 路径规范化函数
    std::string normalizePath(const std::string& path) const;
    
    // 检查路径类型
    RedirectType detectPathType(const std::string& normalized_path) const;
    
    // 获取对应前缀
    std::string getPrefixForType(RedirectType type) const;

    // 辅助工具函数
    static std::vector<std::string> splitPath(const std::string& path);
    static std::string joinPath(const std::vector<std::string>& components);
    static bool isAbsolutePath(const std::string& path);
    static bool startsWith(const std::string& str, const std::string& prefix);
};

} // namespace PathManager

#endif // REDIRECT_MANAGER_HPP