#include "redirect_manager.hpp"
#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace PathManager {

RedirectManager::RedirectManager() 
    : sdcard_prefix_("prefix1"), 
      data_prefix_("prefix2") {
}

void RedirectManager::setSdcardPrefix(const std::string& prefix) {
    sdcard_prefix_ = prefix;
}

void RedirectManager::setDataPrefix(const std::string& prefix) {
    data_prefix_ = prefix;
}
void RedirectManager::setUserId(int userId) {
    user_id = userId;
}

std::string RedirectManager::getSdcardPrefix() const {
    return sdcard_prefix_;
}

std::string RedirectManager::getDataPrefix() const {
    return data_prefix_;
}

std::vector<std::string> RedirectManager::splitPath(const std::string& path) {
    std::vector<std::string> components;
    std::string current;
    
    for (char c : path) {
        if (c == '/') {
            if (!current.empty()) {
                components.push_back(current);
                current.clear();
            }
        } else {
            current += c;
        }
    }
    
    if (!current.empty()) {
        components.push_back(current);
    }
    
    return components;
}

std::string RedirectManager::joinPath(const std::vector<std::string>& components) {
    if (components.empty()) {
        return "/";
    }
    
    std::string result = "/";
    for (size_t i = 0; i < components.size(); ++i) {
        result += components[i];
        if (i < components.size() - 1) {
            result += "/";
        }
    }
    return result;
}

bool RedirectManager::isAbsolutePath(const std::string& path) {
    return !path.empty() && path[0] == '/';
}

bool RedirectManager::startsWith(const std::string& str, const std::string& prefix) {
    if (prefix.size() > str.size()) {
        return false;
    }
    return str.compare(0, prefix.size(), prefix) == 0;
}

std::string RedirectManager::normalizePath(const std::string& path) const {
    if (path.empty()) {
        return "/";
    }
    
    // 分割路径
    std::vector<std::string> components = splitPath(path);
    std::vector<std::string> normalized;
    
    for (const auto& comp : components) {
        if (comp == ".") {
            // 当前目录，忽略
            continue;
        } else if (comp == "..") {
            // 上级目录
            if (!normalized.empty()) {
                normalized.pop_back();
            }
            // 如果已经是根目录，忽略 .. 
        } else {
            normalized.push_back(comp);
        }
    }
    
    // 构建规范化路径
    std::string result = joinPath(normalized);
    
    // 处理多个斜杠的情况
    std::string final_result;
    bool last_slash = false;
    for (char c : result) {
        if (c == '/') {
            if (!last_slash) {
                final_result += c;
                last_slash = true;
            }
        } else {
            final_result += c;
            last_slash = false;
        }
    }
    
    // 确保根路径以 / 结尾
    if (final_result.empty()) {
        return "/";
    }
    
    return final_result;
}

RedirectManager::RedirectType RedirectManager::detectPathType(const std::string& normalized_path) const {
    // 检查是否以 /sdcard 开头
    if (startsWith(normalized_path, "/sdcard")) {
        return RedirectType::STORAGE_EMULATED;
    } //rm -> virtual/storage/emulated/(curr_id)/
    
    // 检查是否以 /storage/emulated/ 开头（但不包括 /storage/emulated/0/）
    if (startsWith(normalized_path, "/storage/emulated/")) {
        // 对于 /storage/emulated/0/ 应该返回 SDCARD
        return RedirectType::STORAGE_EMULATED;
    }// -> virtual/storage/emulated/(curr_id)/
    
    // - /data/data /data/user /data/app
    // 检查是否以 /data 开头
    if (startsWith(normalized_path, "/data/data/")) {
        return RedirectType::DATA;
    }// rm -> virtual/data/user/(curr_id)/

    if (startsWith(normalized_path, "/data/user/")) {
        return RedirectType::DATA;
    }// rm -> virtual/data/user/(curr_id)/
    
    return RedirectType::NONE;
}

std::string RedirectManager::getPrefixForType(RedirectType type) const {
    switch (type) {
        case RedirectType::STORAGE_EMULATED:
            return sdcard_prefix_;
        case RedirectType::DATA:
            return data_prefix_;
        default:
            return "";
    }
}

RedirectManager::RedirectResult RedirectManager::processPath(const std::string& path) const {
    RedirectResult result;
    
    // 规范化路径
    result.normalized_path = normalizePath(path);
    
    // 检测路径类型
    result.type = detectPathType(result.normalized_path);
    
    // 获取对应前缀
    result.prefix = getPrefixForType(result.type);
    
    // 判断是否需要进行重定向
    result.is_redirected = (result.type != RedirectType::NONE);
    
    return result;
}

} // namespace PathManager