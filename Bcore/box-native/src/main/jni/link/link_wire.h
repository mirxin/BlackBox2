#ifndef BOX_LINK_LINK_WIRE_H
#define BOX_LINK_LINK_WIRE_H

// socket 传输层的字节流编解码（纯 header，客户端与服务端各编译一份）。
//
// 不能用 Parcel：它的布局是平台私有的，还带 binder 对象，根本不能 marshal 成
// 字节流。这里只做最朴素的小端定长/长度前缀编码，字段顺序与 link_protocol.h 里的
// 结构体一一对应。对端用连接本身寻址，没有任何需要特殊编码的对象。

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "config/framework_config.h"
#include "link_protocol.h"

namespace box::link::wire
{

    class Writer
    {
    public:
        void i32(int32_t value)
        {
            const uint32_t bits = static_cast<uint32_t>(value);
            buffer_.push_back(static_cast<uint8_t>(bits & 0xFF));
            buffer_.push_back(static_cast<uint8_t>((bits >> 8) & 0xFF));
            buffer_.push_back(static_cast<uint8_t>((bits >> 16) & 0xFF));
            buffer_.push_back(static_cast<uint8_t>((bits >> 24) & 0xFF));
        }

        // nullptr 写成 -1，读侧还原成空串。
        void string(const char *value)
        {
            if (value == nullptr)
            {
                i32(-1);
                return;
            }
            string(value, strlen(value));
        }

        void string(const char *value, size_t length)
        {
            i32(static_cast<int32_t>(length));
            buffer_.insert(buffer_.end(), value, value + length);
        }

        void string(const std::string &value) { string(value.c_str(), value.size()); }

        void strings(const std::vector<std::string> &values)
        {
            i32(static_cast<int32_t>(values.size()));
            for (const std::string &value : values)
            {
                string(value);
            }
        }

        void bytes(const uint8_t *data, size_t size)
        {
            i32(static_cast<int32_t>(size));
            if (data != nullptr && size > 0)
            {
                buffer_.insert(buffer_.end(), data, data + size);
            }
        }

        void bytes(const std::vector<uint8_t> &value) { bytes(value.data(), value.size()); }

        void client_info(const ClientInfo &info)
        {
            i32(info.pid);
            i32(info.uid);
            i32(info.vpid);
            i32(info.vuid);
            i32(info.userId);
            i32(info.baseVUid);
            string(info.packageName);
            string(info.processName);
        }

        void remote_config(const RemoteConfig &config)
        {
            i32(config.userId);
            i32(config.vpid);
            string(config.packageName);
            string(config.internalPrefix);
            string(config.externalPrefix);
            string(config.hostPackage);
        }

        // 框架名单的五份表。
        //
        // 先写一个 presence 掩码，只写带标志的表：**没有标志 = 这一桶保持调用方当前
        // 值**，有标志且为空 = 显式清空。两者必须能区分 —— 否则一次「只下发隐藏名单」
        // 会把对端的自身库表 / shim 表清空，PLT 腿随即开始给自己打补丁。
        void library_sets(const box::config::LibrarySets &sets)
        {
            int32_t mask = 0;
            if (sets.has_hidden) {
                mask |= kLibrarySetHidden;
            }
            if (sets.has_self) {
                mask |= kLibrarySetSelf;
            }
            if (sets.has_shim) {
                mask |= kLibrarySetShim;
            }
            if (sets.has_directories) {
                mask |= kLibrarySetDirectories;
            }
            if (sets.has_probes) {
                mask |= kLibrarySetProbes;
            }
            i32(mask);
            if (sets.has_hidden) {
                strings(sets.hidden);
            }
            if (sets.has_self) {
                strings(sets.self);
            }
            if (sets.has_shim) {
                strings(sets.shim);
            }
            if (sets.has_directories) {
                strings(sets.directories);
            }
            if (sets.has_probes) {
                strings(sets.probes);
            }
        }

        // 消息头：先占位一个 i32 填总长度用不到（SEQPACKET 有消息边界），所以这里
        // 只提供 code 写入。
        void code(uint32_t value) { i32(static_cast<int32_t>(value)); }

        const std::vector<uint8_t> &data() const { return buffer_; }
        std::vector<uint8_t> &data() { return buffer_; }

    private:
        std::vector<uint8_t> buffer_;
    };

    // 解析失败后 ok() 变 false，后续调用全部立即返回 false —— 调用方只需要在最后
    // 检查一次，不必每步都判。
    class Reader
    {
    public:
        Reader(const uint8_t *data, size_t size) : data_(data), size_(size) {}

        bool ok() const { return ok_; }

        bool i32(int32_t *out)
        {
            const uint8_t *raw = nullptr;
            if (out == nullptr || !take(4, &raw))
            {
                return false;
            }
            const uint32_t bits = static_cast<uint32_t>(raw[0]) |
                                  (static_cast<uint32_t>(raw[1]) << 8) |
                                  (static_cast<uint32_t>(raw[2]) << 16) |
                                  (static_cast<uint32_t>(raw[3]) << 24);
            *out = static_cast<int32_t>(bits);
            return true;
        }

        bool string(std::string *out, size_t capacity = kMaxWireString)
        {
            int32_t length = 0;
            if (out == nullptr || !i32(&length))
            {
                return false;
            }
            if (length < 0)
            {
                out->clear();
                return true;
            }
            if (static_cast<size_t>(length) > capacity)
            {
                return fail();
            }
            const uint8_t *raw = nullptr;
            if (!take(static_cast<size_t>(length), &raw))
            {
                return false;
            }
            out->assign(reinterpret_cast<const char *>(raw), static_cast<size_t>(length));
            return true;
        }

        bool string_into(char *out, size_t capacity)
        {
            std::string value;
            if (!string(&value))
            {
                return false;
            }
            copy_truncated(out, capacity, value.c_str());
            return true;
        }

        bool strings(std::vector<std::string> *out, size_t max_count = kMaxHiddenLibraries,
                     size_t max_length = kMaxLibraryName)
        {
            int32_t count = 0;
            if (out == nullptr || !i32(&count))
            {
                return false;
            }
            if (count < 0)
            {
                out->clear();
                return true;
            }
            if (static_cast<size_t>(count) > max_count)
            {
                return fail();
            }
            out->clear();
            out->reserve(static_cast<size_t>(count));
            for (int32_t i = 0; i < count; ++i)
            {
                std::string element;
                if (!string(&element, max_length))
                {
                    return false;
                }
                out->push_back(std::move(element));
            }
            return true;
        }

        bool bytes(std::vector<uint8_t> *out, size_t max_size = kMaxPayload)
        {
            int32_t length = 0;
            if (out == nullptr || !i32(&length))
            {
                return false;
            }
            if (length <= 0)
            {
                out->clear();
                return length == 0 || ok_;
            }
            if (static_cast<size_t>(length) > max_size)
            {
                return fail();
            }
            const uint8_t *raw = nullptr;
            if (!take(static_cast<size_t>(length), &raw))
            {
                return false;
            }
            out->assign(raw, raw + length);
            return true;
        }

        bool client_info(ClientInfo *info)
        {
            if (info == nullptr)
            {
                return fail();
            }
            return i32(&info->pid) && i32(&info->uid) && i32(&info->vpid) && i32(&info->vuid) &&
                   i32(&info->userId) && i32(&info->baseVUid) &&
                   string_into(info->packageName, sizeof(info->packageName)) &&
                   string_into(info->processName, sizeof(info->processName));
        }

        bool remote_config(RemoteConfig *config)
        {
            if (config == nullptr)
            {
                return fail();
            }
            return i32(&config->userId) && i32(&config->vpid) &&
                   string_into(config->packageName, sizeof(config->packageName)) &&
                   string_into(config->internalPrefix, sizeof(config->internalPrefix)) &&
                   string_into(config->externalPrefix, sizeof(config->externalPrefix)) &&
                   string_into(config->hostPackage, sizeof(config->hostPackage));
        }

        // 与 Writer::library_sets 严格对称。任一表超限立即失败（不截断，见 link_protocol.h）。
        bool library_sets(box::config::LibrarySets *sets)
        {
            if (sets == nullptr)
            {
                return fail();
            }
            int32_t mask = 0;
            if (!i32(&mask))
            {
                return false;
            }
            // 收到就代表「显式整份替换」，哪怕是空表。
            sets->has_hidden = (mask & kLibrarySetHidden) != 0;
            sets->has_self = (mask & kLibrarySetSelf) != 0;
            sets->has_shim = (mask & kLibrarySetShim) != 0;
            sets->has_directories = (mask & kLibrarySetDirectories) != 0;
            sets->has_probes = (mask & kLibrarySetProbes) != 0;

            if ((sets->has_hidden && !strings(&sets->hidden, kMaxHiddenLibraries, kMaxLibraryName)) ||
                (sets->has_self && !strings(&sets->self, kMaxHiddenLibraries, kMaxLibraryName)) ||
                (sets->has_shim && !strings(&sets->shim, kMaxHiddenLibraries, kMaxLibraryName)) ||
                (sets->has_directories &&
                 !strings(&sets->directories, kMaxOwnedDirectories, kMaxDirectoryLength)) ||
                (sets->has_probes && !strings(&sets->probes, kMaxHiddenLibraries, kMaxLibraryName)))
            {
                return fail();
            }
            return ok_;
        }

        bool code(uint32_t *out)
        {
            int32_t value = 0;
            if (out == nullptr || !i32(&value))
            {
                return false;
            }
            *out = static_cast<uint32_t>(value);
            return true;
        }

    private:
        bool fail()
        {
            ok_ = false;
            return false;
        }

        bool take(size_t length, const uint8_t **out)
        {
            if (!ok_)
            {
                return false;
            }
            if (length == 0)
            {
                *out = data_ + position_;
                return true;
            }
            if (position_ + length > size_)
            {
                return fail();
            }
            *out = data_ + position_;
            position_ += length;
            return true;
        }

        const uint8_t *data_ = nullptr;
        size_t size_ = 0;
        size_t position_ = 0;
        bool ok_ = true;
    };

} // namespace box::link::wire

#endif // BOX_LINK_LINK_WIRE_H
