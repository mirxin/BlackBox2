/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
#include "link/link.h"

#include "hide/hide.h"
#include "log.h"

static bool maps_line_filter(box_buf_t *line) {
    if (box_config_hidden_library_count() == 0) {
        return false;
    }
    if (line == NULL || line->data == NULL || line->failed) {
        return false;
    }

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
    const char *text = box_buf_cstr(line);
    if (line->failed || text == NULL) {
        return false;
    }
    if (box_config_is_hidden_library(text + cursor)) {
        line->size = 0;
        return true;
    }
    return false;
}

static bool extra_disguise_matcher(const char *path) {
    if (path == NULL || path[0] != '/') {
        return false;
    }
    return box_config_is_hidden_library(path);
}

static size_t apply_published(void) {
    box_hide_set_maps_line_filter(&maps_line_filter);
    box_hide_set_extra_disguise_matcher(&extra_disguise_matcher);

    const size_t applied = box_config_hidden_library_count();

    if (!box_hide_has_map_read_hook()) {
        LOGW("link: hide map_hider is not installed; %zu hidden libraries recorded "
             "but /proc/self/maps views stay visible",
             applied);
        return 0;
    }

    if (!box_hide_verify_map_view()) {
        LOGE("link: hide map view is inconsistent after applying %zu filter(s)", applied);
    }

    LOGI("link: applied %zu hidden library filter(s)", applied);
    return applied;
}

size_t box_link_set_hidden_libraries(const box_name_list_t *libraries) {
    box_config_publish_hidden(libraries);
    return apply_published();
}

size_t box_link_set_library_sets(const box_config_library_sets_t *sets) {
    box_config_publish(sets);
    return apply_published();
}
