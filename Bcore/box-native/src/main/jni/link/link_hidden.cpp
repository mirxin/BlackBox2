#include "link_hidden.h"

#include <atomic>
#include <cstring>
#include <mutex>

#include "hide/map_hider.h"
#include "hide/phdr_hider.h"
#include "link_protocol.h"
#include "log.h"

namespace box::link
{
    namespace
    {

        // 名单规模有硬上限：maps 过滤器在 read 热路径上逐行调用，这里必须是
        // O(条目数) 的定长数组比较，不能有任何分配与加锁。见 link_protocol.h 的
        // kMaxHiddenLibraries（下发侧已经卡过一遍）。
        constexpr size_t kMaxEntries = 64;

        struct LibraryName
        {
            // 归一化后的短名（不含 "lib" 前缀与 ".so" 后缀），如 "frida-agent"。
            char name[kMaxLibraryName] = {};
        };

        LibraryName g_entries[kMaxEntries];
        std::atomic<size_t> g_count{0};

        // 发布顺序：先写满 g_entries，再一次性发布 g_count。过滤器读 g_count 之后
        // 才读 g_entries，acquire/release 保证它看到的条目已经写完。
        std::mutex g_publish_mutex;

        // 把 "libfoo.so" / "libfoo" / "foo" 统一成 "foo"。
        // 与 hide/hide_init.cpp 的 kHiddenLibraries 用的是同一种写法（短名），
        // 但下发的名单来自 Java 侧，写法不可控，所以这里做一次归一。
        void normalize(const std::string &input, char *out, size_t size)
        {
            const char *name = input.c_str();
            const char *slash = strrchr(name, '/');
            if (slash != nullptr)
            {
                name = slash + 1;
            }
            const size_t length = strlen(name);
            if (length > 3 && strncmp(name, "lib", 3) == 0)
            {
                name += 3;
            }
            std::string trimmed(name);
            if (trimmed.size() > 3 && trimmed.compare(trimmed.size() - 3, 3, ".so") == 0)
            {
                trimmed.resize(trimmed.size() - 3);
            }
            copy_truncated(out, size, trimmed.c_str());
        }

        bool matches_name(const char *path)
        {
            if (path == nullptr || path[0] != '/')
            {
                return false;
            }
            const char *slash = strrchr(path, '/');
            const char *basename = slash != nullptr ? slash + 1 : path;

            const size_t count = g_count.load(std::memory_order_acquire);
            for (size_t i = 0; i < count; ++i)
            {
                // 条目已归一化成短名（"foo"），而 basename 可能是 "libfoo.so" /
                // "libfoo" / "foo.so" / "foo" 四种形态之一，逐个比。
                const char *entry = g_entries[i].name;
                if (strcmp(basename, entry) == 0)
                {
                    return true;
                }
                // "foo.so"
                const size_t entry_length = strlen(entry);
                if (strncmp(basename, entry, entry_length) == 0 &&
                    strcmp(basename + entry_length, ".so") == 0)
                {
                    return true;
                }
                if (strncmp(basename, "lib", 3) != 0)
                {
                    continue;
                }
                // "libfoo"
                const char *stripped = basename + 3;
                if (strcmp(stripped, entry) == 0)
                {
                    return true;
                }
                // "libfoo.so"
                if (strncmp(stripped, entry, entry_length) == 0 &&
                    strcmp(stripped + entry_length, ".so") == 0)
                {
                    return true;
                }
            }
            return false;
        }

        // maps 行形如：
        //   7f0b1c0000-7f0b1c4000 r-xp 00000000 fd:01 1234 /data/app/.../libfoo.so
        // 路径是行尾最后一个空格之后的内容。这里不重新解析地址/权限，只取尾巴比对。
        bool maps_line_filter(std::string &line)
        {
            if (g_count.load(std::memory_order_acquire) == 0)
            {
                return false;
            }

            // 行尾可能带 '\n'（map_hider 把 read 的结果按行切开后原样传入）。
            size_t end = line.size();
            while (end > 0 && (line[end - 1] == '\n' || line[end - 1] == '\r'))
            {
                --end;
            }
            if (end == 0)
            {
                return false;
            }

            size_t cursor = end;
            while (cursor > 0 && line[cursor - 1] != ' ')
            {
                --cursor;
            }
            if (cursor == end || line[cursor] != '/')
            {
                return false;
            }
            return matches_name(line.c_str() + cursor);
        }

        // dl_iterate_phdr 的追加判定：必须是纯函数式的、无锁的。
        bool extra_disguise_matcher(const char *path)
        {
            return matches_name(path);
        }

        void publish(const std::vector<std::string> &libraries)
        {
            const size_t count = libraries.size() < kMaxEntries ? libraries.size() : kMaxEntries;
            // 先清零，再发布 count：过滤器只在 count 之内读条目。
            g_count.store(0, std::memory_order_release);
            for (size_t i = 0; i < count; ++i)
            {
                normalize(libraries[i], g_entries[i].name, sizeof(g_entries[i].name));
            }
            g_count.store(count, std::memory_order_release);
        }

    } // namespace

    size_t set_hidden_libraries(const std::vector<std::string> &libraries)
    {
        std::lock_guard<std::mutex> lock(g_publish_mutex);
        publish(libraries);

        // 两条通道各挂一次，都幂等：
        //   - maps 行过滤器：/proc/self/maps 与 smaps 的文本视图；
        //   - dl_iterate_phdr 追加判定：libc 枚举视图。
        // hide 模块没装成行过滤器时（install_map_hider 失败），set_maps_line_filter
        // 仍然只是写一个原子槽，不会有副作用。
        box::hide::set_maps_line_filter(&maps_line_filter);
        box::hide::set_extra_disguise_matcher(&extra_disguise_matcher);

        if (!box::hide::has_map_read_hook())
        {
            LOGW("link: hide map_hider is not installed; %zu hidden libraries recorded "
                 "but /proc/self/maps views stay visible",
                 libraries.size());
            return 0;
        }

        // 过滤器刚生效，视图第一次被改写。这里立刻做一次自检：hook 之后的 maps 里
        // 不允许出现原始视图里没有的区间。行过滤器只会删行，正常永远不会触发；
        // 一旦触发说明转换路径造出了内核里不存在的区间（例如策略在运行期关掉合并，
        // 而某条流里还压着已经推过 end 的合并条目）。扫描器按这种区间去读内存会
        // 读到从没见过的地址，宁可整体关掉 map hider 也不能把错误视图交出去。
        if (!box::hide::verify_map_view())
        {
            box::hide::set_map_hider_enabled(false);
            LOGE("link: hide map hider disabled after self-check failure");
            return 0;
        }

        const size_t applied = g_count.load(std::memory_order_acquire);
        LOGI("link: applied %zu hidden library filter(s)", applied);
        return applied;
    }

} // namespace box::link
