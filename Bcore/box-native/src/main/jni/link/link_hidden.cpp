#include "link_hidden.h"

#include "config/framework_config.h"
#include "hide/map_hider.h"
#include "hide/phdr_hider.h"
#include "log.h"

// 服务进程下发的「需要隐藏的 so 列表」。
//
// 这里**不再自己维护名单**：名单只有一个存放点（config/framework_config 的不可变
// 快照），hide/map_hider 的行过滤器、hide/phdr_hider 的枚举过滤器、exec_shim 的
// 解包表与 PLT 后端的忽略表全部从那里查。本文件只负责两件事：
//   1. 把下发的内容发布进 config（整份替换，不是追加）；
//   2. 把 hide 的两个挂点接上 —— 它们查的就是 config 的那份快照。
//
// 挂点幂等：重复下发只是换快照指针，不需要重复 hook。
namespace box::link
{
    namespace
    {

        // maps 行形如：
        //   7f0b1c0000-7f0b1c4000 r-xp 00000000 fd:01 1234 /data/app/.../libfoo.so
        // 路径是行尾最后一个空格之后的内容。这里不重新解析地址/权限，只取尾巴比对。
        bool maps_line_filter(std::string &line)
        {
            if (box::config::hidden_library_count() == 0)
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
            return box::config::is_hidden_library(line.c_str() + cursor);
        }

        // dl_iterate_phdr 的追加判定：必须是纯函数式的、无锁的。
        bool extra_disguise_matcher(const char *path)
        {
            if (path == nullptr || path[0] != '/')
            {
                return false;
            }
            return box::config::is_hidden_library(path);
        }

    } // namespace

    namespace
    {

        // 两条挂点接线 + 视图自检。set_hidden_libraries 与 set_library_sets 共用。
        size_t apply_published()
        {
            // 两条通道各挂一次，都幂等：
            //   - maps 行过滤器：/proc/self/maps 与 smaps 的文本视图；
            //   - dl_iterate_phdr 追加判定：libc 枚举视图。
            // hide 模块没装成行过滤器时（install_map_hider 失败），set_maps_line_filter
            // 仍然只是写一个原子槽，不会有副作用。
            box::hide::set_maps_line_filter(&maps_line_filter);
            box::hide::set_extra_disguise_matcher(&extra_disguise_matcher);

            const size_t applied = box::config::hidden_library_count();

            if (!box::hide::has_map_read_hook())
            {
                LOGW("link: hide map_hider is not installed; %zu hidden libraries recorded "
                     "but /proc/self/maps views stay visible",
                     applied);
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

            LOGI("link: applied %zu hidden library filter(s)", applied);
            return applied;
        }

    } // namespace

    size_t set_hidden_libraries(const std::vector<std::string> &libraries)
    {
        // 整份替换：把它作为「隐藏」桶的完整内容发布出去。其余桶（自身库 / shim 表 /
        // 自有目录 / 探针模块）由 service 的完整下发负责，这里不动。
        box::config::publish_hidden(libraries);
        return apply_published();
    }

    size_t set_library_sets(const box::config::LibrarySets &sets)
    {
        box::config::publish(sets);
        return apply_published();
    }

} // namespace box::link
