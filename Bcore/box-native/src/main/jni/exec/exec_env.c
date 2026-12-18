#include <limits.h>
#include <string.h>
#include <sys/stat.h>

#include "common/syscall_util.h"
#include "common/util.h"
#include "exec/exec.h"
#include "io/io.h"
#include "vm_vpid.h"

#define BOX_EXEC_MAX_ENV 512
// 留一格给结尾 NULL
#define BOX_EXEC_ENV_CAPACITY (BOX_EXEC_MAX_ENV - 1)
#define BOX_EXEC_LIBRARY_PATH_CAPACITY 8192
#define BOX_EXEC_PRELOAD_CAPACITY 4096
#define BOX_EXEC_INJECTED_ENV_ENTRIES 4

// 缓冲全放 .bss：execve 可能在 vfork 子进程里执行，不能分配。
typedef struct box_exec_env_scratch {
    char *final_env[BOX_EXEC_MAX_ENV];
    char ld_library_path[BOX_EXEC_LIBRARY_PATH_CAPACITY];
    char ld_preload[BOX_EXEC_PRELOAD_CAPACITY];
    char runpath[4096];
    char item[PATH_MAX];
    char mapped_item[PATH_MAX];
    char directory[PATH_MAX];
    char lib_directory[PATH_MAX];
    char mapped_library_path[BOX_EXEC_LIBRARY_PATH_CAPACITY];
    char mapped_preload[BOX_EXEC_PRELOAD_CAPACITY];
    char merged_preload[BOX_EXEC_PRELOAD_CAPACITY];
    char ld_library_entry[BOX_EXEC_LIBRARY_PATH_CAPACITY + 32];
    char ld_preload_entry[BOX_EXEC_PRELOAD_CAPACITY + 32];
    char box_vpid_entry[64];
    char list_item[PATH_MAX];
    char list_mapped[PATH_MAX];
} box_exec_env_scratch_t;

static box_exec_env_scratch_t g_env_scratch;

static bool entry_name_is(const char *entry, size_t name_length, const char *name) {
    const size_t length = strlen(name);
    return name_length == length && memcmp(entry, name, length) == 0;
}

static bool is_blank(char value) {
    return value == ':' || value == ' ' || value == '\t' || value == '\n' || value == '\r';
}

// 切分后全等比较：libvmpreload.so 是 libvmpreload.so.bak 的子串。
static bool preload_list_has(const char *list, const char *entry) {
    if (list == NULL || entry == NULL || entry[0] == '\0') {
        return false;
    }
    const size_t entry_length = strlen(entry);
    const char *cursor = list;
    while (*cursor != '\0') {
        while (is_blank(*cursor)) {
            ++cursor;
        }
        const char *start = cursor;
        while (*cursor != '\0' && !is_blank(*cursor)) {
            ++cursor;
        }
        const size_t length = (size_t)(cursor - start);
        if (length == entry_length && memcmp(start, entry, length) == 0) {
            return true;
        }
    }
    return false;
}

// 冒号分隔的路径表。旧实现是 ColonList 类，C 里改成「结构体 + 一组函数」，
// 语义逐条对齐（add 去重、超长置 ok=false 并拒绝）。
typedef struct box_exec_colon_list {
    char *buffer;
    size_t capacity;
    size_t length;
    bool ok;
} box_exec_colon_list_t;

static void colon_list_init(box_exec_colon_list_t *list, char *target, size_t size) {
    list->buffer = target;
    list->capacity = size;
    list->length = 0;
    list->ok = true;
    if (target != NULL && size > 0) {
        target[0] = '\0';
    } else {
        list->ok = false;
    }
}

static bool colon_list_contains(const box_exec_colon_list_t *list, const char *item,
                                size_t count) {
    if (list->buffer == NULL) {
        return false;
    }
    size_t start = 0;
    while (start < list->length) {
        size_t end = start;
        while (end < list->length && list->buffer[end] != ':') {
            ++end;
        }
        if (end - start == count && memcmp(list->buffer + start, item, count) == 0) {
            return true;
        }
        start = end + 1;
    }
    return false;
}

static bool colon_list_add_span(box_exec_colon_list_t *list, const char *item, size_t count) {
    if (!list->ok) {
        return false;
    }
    if (count == 0 || colon_list_contains(list, item, count)) {
        return true;
    }
    const size_t extra = (list->length != 0 ? 1 : 0) + count;
    if (list->length + extra + 1 > list->capacity) {
        list->ok = false;
        return false;
    }
    if (list->length != 0) {
        list->buffer[list->length++] = ':';
    }
    memcpy(list->buffer + list->length, item, count);
    list->length += count;
    list->buffer[list->length] = '\0';
    return true;
}

static bool colon_list_add(box_exec_colon_list_t *list, const char *item) {
    return item != NULL && colon_list_add_span(list, item, strlen(item));
}

// 超长或写满返回 false：半成品路径表比原表更危险。
static bool map_path_list_into(const char *value, char separator, char *out, size_t capacity,
                               const box_exec_shim_paths_t *shim) {
    box_fixed_buffer_t writer;
    box_fixed_buffer_init(&writer, out, capacity);
    size_t start = 0;
    bool changed = false;
    while (true) {
        const char *cursor = value + start;
        const char *end = strchr(cursor, separator);
        const size_t length = (end != NULL) ? (size_t)(end - cursor) : strlen(cursor);

        if (length >= PATH_MAX) {
            return false;
        }
        char *item = g_env_scratch.list_item;
        memcpy(item, cursor, length);
        item[length] = '\0';

        const char *mapped = item;
        if (length != 0 && !(shim != NULL && box_exec_is_shim_directory_path(item, shim))) {
            mapped = box_io_apply_redirect_into(item, g_env_scratch.list_mapped, PATH_MAX);
            if (mapped != item) {
                changed = true;
            }
        }
        box_fixed_buffer_append(&writer, mapped);

        if (end == NULL) {
            break;
        }
        box_fixed_buffer_append_char(&writer, separator);
        start += length + 1;
    }
    return writer.ok && changed;
}

static bool map_preload_list_into(const char *value, char *out, size_t capacity,
                                  const box_exec_shim_paths_t *shim) {
    box_fixed_buffer_t writer;
    box_fixed_buffer_init(&writer, out, capacity);
    bool changed = false;
    bool first = true;
    const char *cursor = value;
    while (*cursor != '\0') {
        while (is_blank(*cursor)) {
            ++cursor;
        }
        const char *start = cursor;
        while (*cursor != '\0' && !is_blank(*cursor)) {
            ++cursor;
        }
        const size_t length = (size_t)(cursor - start);
        if (length == 0) {
            continue;
        }
        if (length >= PATH_MAX) {
            return false;
        }

        char *item = g_env_scratch.list_item;
        memcpy(item, start, length);
        item[length] = '\0';

        const char *mapped = item;
        if (!(shim != NULL && box_exec_is_shim_directory_path(item, shim))) {
            mapped = box_io_apply_redirect_into(item, g_env_scratch.list_mapped, PATH_MAX);
            if (mapped != item) {
                changed = true;
            }
        }
        if (!first) {
            box_fixed_buffer_append_char(&writer, ' ');
        }
        box_fixed_buffer_append(&writer, mapped);
        first = false;
    }
    return writer.ok && changed;
}

static void append_colon_items(box_exec_colon_list_t *list, const char *value) {
    if (value == NULL) {
        return;
    }
    const char *cursor = value;
    while (*cursor != '\0' && list->ok) {
        const char *end = strchr(cursor, ':');
        const size_t length = (end != NULL) ? (size_t)(end - cursor) : strlen(cursor);
        if (length != 0) {
            colon_list_add_span(list, cursor, length);
        }
        if (end == NULL) {
            break;
        }
        cursor = end + 1;
    }
}

static bool append_runpath(const box_exec_env_request_t *request,
                           box_exec_colon_list_t *list) {
    if (!box_exec_read_elf_runpath_into(request->guest_elf, g_env_scratch.runpath,
                                        sizeof(g_env_scratch.runpath))) {
        return false;
    }
    bool changed = false;
    const char *cursor = g_env_scratch.runpath;
    while (*cursor != '\0' && list->ok) {
        const char *end = strchr(cursor, ':');
        const size_t length = (end != NULL) ? (size_t)(end - cursor) : strlen(cursor);
        if (length != 0 && length < PATH_MAX) {
            memcpy(g_env_scratch.item, cursor, length);
            g_env_scratch.item[length] = '\0';
            const char *target = box_io_apply_redirect_into(g_env_scratch.item,
                                                            g_env_scratch.mapped_item,
                                                            PATH_MAX);
            if (target != g_env_scratch.item) {
                colon_list_add(list, target);
                changed = true;
            }
        }
        if (end == NULL) {
            break;
        }
        cursor = end + 1;
    }
    return changed;
}

static bool append_sibling_lib(const box_exec_env_request_t *request,
                               box_exec_colon_list_t *list) {
    const char *slash = strrchr(request->guest_elf, '/');
    if (slash == NULL) {
        return false;
    }
    const size_t length = (size_t)(slash - request->guest_elf);
    if (length + 1 > sizeof(g_env_scratch.directory)) {
        return false;
    }
    memcpy(g_env_scratch.directory, request->guest_elf, length);
    g_env_scratch.directory[length] = '\0';
    if (strcmp(box_util_base_name(g_env_scratch.directory), "bin") != 0) {
        return false;
    }

    box_fixed_buffer_t writer;
    box_fixed_buffer_init(&writer, g_env_scratch.lib_directory,
                          sizeof(g_env_scratch.lib_directory));
    box_fixed_buffer_append(&writer, g_env_scratch.directory);
    box_fixed_buffer_append(&writer, "/../lib");
    struct stat info;
    memset(&info, 0, sizeof(info));
    if (!writer.ok || sys_fstatat(AT_FDCWD, g_env_scratch.lib_directory, &info, 0) != 0 ||
        !S_ISDIR(info.st_mode)) {
        return false;
    }
    colon_list_add(list, g_env_scratch.lib_directory);
    return true;
}

// NULL 表示溢出或不可用，调用方沿用原 envp。
char *const *box_exec_build_exec_env(const box_exec_env_request_t *request) {
    // C: 旧实现的入参是 const ExecEnvRequest&，空引用不可能存在；C 里指针可以为空，
    //    因此补一条防御性判断。返回 NULL 的语义就是“沿用原 envp”，与其它失败路径一致。
    if (request == NULL) {
        return NULL;
    }
    box_exec_env_scratch_t *s = &g_env_scratch;

    // C: 旧实现用数组引用绑定到 scratch 成员（char (&ld_library_path)[N] = s.x）。
    //    C 里直接用指针，读写仍是同一块 .bss 内存。
    char *ld_library_path = s->ld_library_path;
    char *ld_preload = s->ld_preload;
    const size_t ld_library_path_size = sizeof(s->ld_library_path);
    const size_t ld_preload_size = sizeof(s->ld_preload);
    ld_preload[0] = '\0';

    bool has_ld_library_path = false;
    bool has_ld_preload = false;
    bool env_changed = false;

    box_exec_colon_list_t library_list;
    colon_list_init(&library_list, ld_library_path, ld_library_path_size);

    if (request->guest_elf != NULL && append_runpath(request, &library_list)) {
        env_changed = true;
    }
    if (request->guest_elf != NULL && library_list.length == 0 && library_list.ok &&
        append_sibling_lib(request, &library_list)) {
        env_changed = true;
    }

    for (size_t i = 0; request->envp != NULL && request->envp[i] != NULL; ++i) {
        const char *entry = request->envp[i];
        const char *equals = strchr(entry, '=');
        if (equals == NULL) {
            continue;
        }
        const size_t name_length = (size_t)(equals - entry);

        if (entry_name_is(entry, name_length, "LD_LIBRARY_PATH")) {
            const bool changed = map_path_list_into(equals + 1, ':', s->mapped_library_path,
                                                    sizeof(s->mapped_library_path),
                                                    request->shim);
            append_colon_items(&library_list,
                               changed ? s->mapped_library_path : equals + 1);
            has_ld_library_path = true;
            env_changed = env_changed || changed;
        } else if (entry_name_is(entry, name_length, "LD_PRELOAD")) {
            const bool changed = map_preload_list_into(equals + 1, s->mapped_preload,
                                                       sizeof(s->mapped_preload),
                                                       request->shim);
            box_fixed_buffer_t writer;
            box_fixed_buffer_init(&writer, ld_preload, ld_preload_size);
            if (!box_fixed_buffer_append(&writer, changed ? s->mapped_preload : equals + 1)) {
                return NULL;
            }
            has_ld_preload = true;
            env_changed = env_changed || changed;
        }
    }

    if (library_list.length != 0) {
        has_ld_library_path = true;
        env_changed = true;
    }
    if (!library_list.ok) {
        return NULL;
    }

    if (request->inject_guest && request->shim != NULL &&
        request->shim->library[0] != '\0') {
        colon_list_add(&library_list, request->shim->directory);
        has_ld_library_path = true;
        if (!library_list.ok) {
            return NULL;
        }

        if (!preload_list_has(ld_preload, request->shim->library)) {
            box_fixed_buffer_t writer;
            box_fixed_buffer_init(&writer, s->merged_preload, sizeof(s->merged_preload));
            box_fixed_buffer_append(&writer, ld_preload);
            if (writer.length != 0) {
                box_fixed_buffer_append_char(&writer, ' ');
            }
            box_fixed_buffer_append(&writer, request->shim->library);
            if (!writer.ok) {
                return NULL;
            }
            memcpy(ld_preload, s->merged_preload, writer.length + 1);
        }
        has_ld_preload = true;
        env_changed = true;
    }

    if (!env_changed && !request->inject_guest) {
        return NULL;
    }

    char **final_env = s->final_env;
    size_t env_count = 0;
    bool overflow = false;

    for (size_t i = 0; request->envp != NULL && request->envp[i] != NULL; ++i) {
        const char *entry = request->envp[i];
        const char *equals = strchr(entry, '=');
        const size_t name_length = equals != NULL ? (size_t)(equals - entry) : 0;

        if (request->inject_guest && equals != NULL &&
            entry_name_is(entry, name_length, BOX_PRELOAD_VPID_ENV_NAME)) {
            continue;
        }
        if (equals != NULL && has_ld_library_path &&
            entry_name_is(entry, name_length, "LD_LIBRARY_PATH")) {
            continue;
        }
        if (equals != NULL && has_ld_preload &&
            entry_name_is(entry, name_length, "LD_PRELOAD")) {
            continue;
        }
        if (env_count >= BOX_EXEC_ENV_CAPACITY) {
            overflow = true;
            break;
        }
        final_env[env_count++] = (char *)entry;
    }

    if (!overflow && request->inject_guest) {
        const box_io_redirect_snapshot_t *config = box_io_redirect_snapshot();
        if (env_count + BOX_EXEC_INJECTED_ENV_ENTRIES > BOX_EXEC_ENV_CAPACITY) {
            overflow = true;
        } else {
            // vpid 为 -1 时不下发，子进程按非虚拟进程处理。
            const int vpid = config != NULL ? config->vpid : BOX_PRELOAD_VPID_UNKNOWN;
            if (vpid >= 0) {
                if (env_count >= BOX_EXEC_ENV_CAPACITY) {
                    overflow = true;
                } else {
                    box_fixed_buffer_t writer;
                    box_fixed_buffer_init(&writer, s->box_vpid_entry,
                                          sizeof(s->box_vpid_entry));
                    box_fixed_buffer_append(&writer, BOX_PRELOAD_VPID_ENV_NAME);
                    box_fixed_buffer_append_char(&writer, '=');
                    box_fixed_buffer_append_decimal(&writer, vpid);
                    if (writer.ok) {
                        final_env[env_count++] = s->box_vpid_entry;
                    }
                }
            }
        }
    }

    if (!overflow && has_ld_library_path) {
        // 非 inject_guest 分支没有上面那条 +INJECTED_ENV_ENTRIES 的粗粒度检查：
        // envp 本身接近上限时，这里必须逐条确认还有槽位（含结尾 NULL 那格）。
        if (env_count >= BOX_EXEC_ENV_CAPACITY) {
            overflow = true;
        } else {
            box_fixed_buffer_t writer;
            box_fixed_buffer_init(&writer, s->ld_library_entry, sizeof(s->ld_library_entry));
            box_fixed_buffer_append(&writer, "LD_LIBRARY_PATH=");
            box_fixed_buffer_append(&writer, ld_library_path);
            if (writer.ok) {
                final_env[env_count++] = s->ld_library_entry;
            } else {
                overflow = true;
            }
        }
    }
    if (!overflow && has_ld_preload) {
        if (env_count >= BOX_EXEC_ENV_CAPACITY) {
            overflow = true;
        } else {
            box_fixed_buffer_t writer;
            box_fixed_buffer_init(&writer, s->ld_preload_entry, sizeof(s->ld_preload_entry));
            box_fixed_buffer_append(&writer, "LD_PRELOAD=");
            box_fixed_buffer_append(&writer, ld_preload);
            if (writer.ok) {
                final_env[env_count++] = s->ld_preload_entry;
            } else {
                overflow = true;
            }
        }
    }

    final_env[env_count] = NULL;
    return overflow ? NULL : final_env;
}
