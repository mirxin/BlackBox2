// 服务进程下发的「需要隐藏的 so 列表」。
//
// 这里不自己维护名单：名单只有一个存放点（Config 的不可变快照），hide/map_hider 的
// 行过滤器与 hide/phdr_hider 的枚举过滤器都从那里查。本文件只做两件事：
//   1. 把下发的内容发布进 Config（整份替换，不是追加）；
//   2. 把 hide 的两个挂点接上。
//
// 挂点幂等：重复下发只是换快照指针，不需要重复 hook。

#include "link/link.h"

#include "hide/hide.h"
#include "log.h"

// maps 行形如：
//   7f0b1c0000-7f0b1c4000 r-xp 00000000 fd:01 1234 /data/app/.../libfoo.so
// 路径是行尾最后一个空格之后的内容。这里不重新解析地址/权限，只取尾巴比对。
//
// C: 旧签名是 bool(std::string &line)，C 契约是 bool(box_buf_t *line)。两者都允许
//    就地改写/清空（返回 true 且 size == 0 表示丢弃该行）；本实现与旧实现一样只读
//    不写，因此这里不做任何 box_buf 修改，只按 data/size 扫描。
static bool maps_line_filter(box_buf_t *line) {
    if (box_config_hidden_library_count() == 0) {
        return false;
    }
    if (line == NULL || line->data == NULL) {
        return false;
    }

    // 行尾可能带 '\n'（map_hider 把 read 的结果按行切开后原样传入）。
    size_t end = line->size;
    while (end > 0 && (line->data[end - 1] == '\n' || line->data[end - 1] == '\r')) {
        --end;
    }
    if (end == 0) {
        return false;
    }

    size_t cursor = end;
    while (cursor > 0 && line->data[cursor - 1] != ' ') {
        --cursor;
    }
    if (cursor == end || line->data[cursor] != '/') {
        return false;
    }
    // map_hider 调用过滤器前用 box_buf_cstr() 补过结尾 '\0'，这里再取一次是幂等的
    // （必要时补写 '\0'），保证传下去的一定是合法 C 字符串。
    //
    // C: box_buf_cstr 在扩容失败/缓冲已标记 failed 时返回静态空串，此时 cursor 处不再
    //    是有效内存，必须先挡掉（旧实现用的是 std::string，不存在这个失败态）。
    if (line->failed) {
        return false;
    }
    return box_config_is_hidden_library(box_buf_cstr(line) + cursor);
}

// dl_iterate_phdr 的追加判定：必须是纯函数式的、无锁的。
static bool extra_disguise_matcher(const char *path) {
    if (path == NULL || path[0] != '/') {
        return false;
    }
    return box_config_is_hidden_library(path);
}

// 两条挂点接线 + 视图自检。set_hidden_libraries 与 set_library_sets 共用。
static size_t apply_published(void) {
    // 两条通道各挂一次，都幂等：
    //   - maps 行过滤器：/proc/self/maps 与 smaps 的文本视图；
    //   - dl_iterate_phdr 追加判定：libc 枚举视图。
    // hide 模块没装成行过滤器时（install_map_hider 失败），set_maps_line_filter 仍然
    // 只是写一个原子槽，不会有副作用。
    box_hide_set_maps_line_filter(&maps_line_filter);
    box_hide_set_extra_disguise_matcher(&extra_disguise_matcher);

    const size_t applied = box_config_hidden_library_count();

    if (!box_hide_has_map_read_hook()) {
        LOGW("link: hide map_hider is not installed; %zu hidden libraries recorded "
             "but /proc/self/maps views stay visible",
             applied);
        return 0;
    }

    // 换上新名单之后再自检一次视图：hook 之后的 maps 里不允许出现原始视图里没有的
    // 区间。行过滤器只会删行，正常永远不会触发；一旦触发说明转换路径造出了内核里不
    // 存在的区间，扫描器按它去读会读到从没见过的地址。
    //
    // 没有可以降级到的开关（hide 的行为在编译期固定），所以这里只报错并继续：名单
    // 已经发布，返回值仍按已生效条目数上报。
    if (!box_hide_verify_map_view()) {
        LOGE("link: hide map view is inconsistent after applying %zu filter(s)", applied);
    }

    LOGI("link: applied %zu hidden library filter(s)", applied);
    return applied;
}

size_t box_link_set_hidden_libraries(const box_name_list_t *libraries) {
    // 整份替换：把它作为「隐藏」桶的完整内容发布出去。其余桶（自身库 / shim 表 /
    // 自有目录）由 service 的完整下发负责，这里不动。
    box_config_publish_hidden(libraries);
    return apply_published();
}

size_t box_link_set_library_sets(const box_config_library_sets_t *sets) {
    box_config_publish(sets);
    return apply_published();
}
