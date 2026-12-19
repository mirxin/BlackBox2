#include "hide/hide.h"

#include <limits.h>
#include <string.h>

#include "common/xdl-bridge.h"
#include "log.h"

static void own_library_dir(char *out, size_t capacity) {
    if (out == NULL || capacity == 0) {
        return;
    }
    out[0] = '\0';

    xdl_info_t info;
    memset(&info, 0, sizeof(info));
    if (!box_xdl_address_info((void *)(void (*)(void))&box_hide_preload_init, &info) ||
        info.dli_fname == NULL) {
        return;
    }

    const char *path = info.dli_fname;
    const char *slash = strrchr(path, '/');
    if (slash == NULL) {
        return;
    }
    const size_t length = (size_t)(slash - path) + 1;
    if (length >= capacity) {
        return;
    }
    memcpy(out, path, length);
    out[length] = '\0';
}

void box_hide_preload_init(void) {
    const int map_hooks = box_hide_install_map_hider();
    if (map_hooks > 0) {
        LOGI("hide preload: installed map hider with %d hooks", map_hooks);
    } else if (!box_hide_has_map_read_hook()) {
        LOGW("hide preload: map hider unavailable (0 hooks); maps stays unfiltered");
    }

    const int prop_hooks = box_hide_install_fake_prop_hooks();
    LOGI("hide preload: installed fake property hooks with %d hooks", prop_hooks);

    char directory[PATH_MAX];
    own_library_dir(directory, sizeof(directory));
    box_hide_install_phdr_hider(directory);
}
