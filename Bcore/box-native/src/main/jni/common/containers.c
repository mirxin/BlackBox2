#include "common/containers.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---------------------------------------------------------------------------
// box_buf_t
// ---------------------------------------------------------------------------

void box_buf_free(box_buf_t *buf) {
    if (buf == NULL) {
        return;
    }
    free(buf->data);
    buf->data = NULL;
    buf->size = 0;
    buf->capacity = 0;
    buf->failed = false;
}

void box_buf_reset(box_buf_t *buf) {
    if (buf == NULL) {
        return;
    }
    buf->size = 0;
    buf->failed = false;
}

bool box_buf_ok(const box_buf_t *buf) {
    // 空缓冲（所有字段为零）视为成功：读取侧只关心 data/size。
    return buf == NULL || !buf->failed;
}

bool box_buf_reserve(box_buf_t *buf, size_t additional) {
    if (buf == NULL) {
        return false;
    }
    if (buf->failed) {
        return false;
    }
    if (additional <= buf->capacity - buf->size) {
        return true;
    }
    if (additional > SIZE_MAX - buf->size) {
        buf->failed = true;
        return false;
    }

    const size_t needed = buf->size + additional;
    // 倍增增长，但不超过 needed 的两倍，避免一次要太多。
    size_t next = buf->capacity == 0 ? 64 : buf->capacity;
    while (next < needed) {
        if (next > SIZE_MAX / 2) {
            next = needed;
            break;
        }
        next *= 2;
    }

    uint8_t *data = (uint8_t *)realloc(buf->data, next);
    if (data == NULL) {
        buf->failed = true;
        return false;
    }
    buf->data = data;
    buf->capacity = next;
    return true;
}

bool box_buf_append(box_buf_t *buf, const void *data, size_t size) {
    if (buf == NULL) {
        return false;
    }
    if (size == 0) {
        return !buf->failed;
    }
    if (data == NULL) {
        buf->failed = true;
        return false;
    }
    if (!box_buf_reserve(buf, size)) {
        return false;
    }
    memcpy(buf->data + buf->size, data, size);
    buf->size += size;
    return true;
}

bool box_buf_append_byte(box_buf_t *buf, uint8_t value) {
    return box_buf_append(buf, &value, 1);
}

bool box_buf_append_cstr(box_buf_t *buf, const char *text) {
    if (text == NULL) {
        return box_buf_ok(buf);
    }
    return box_buf_append(buf, text, strlen(text));
}

bool box_buf_append_fmt(box_buf_t *buf, const char *format, ...) {
    if (buf == NULL || format == NULL) {
        return false;
    }
    if (buf->failed) {
        return false;
    }

    va_list args;
    va_start(args, format);
    va_list probe;
    va_copy(probe, args);
    const int wanted = vsnprintf(NULL, 0, format, probe);
    va_end(probe);
    if (wanted < 0) {
        va_end(args);
        buf->failed = true;
        return false;
    }
    const size_t length = (size_t)wanted;
    if (!box_buf_reserve(buf, length + 1)) {
        va_end(args);
        return false;
    }
    // 先写进尾部再提交 size：保留尾巴能给后续 box_buf_cstr 复用。
    const int written = vsnprintf((char *)buf->data + buf->size, length + 1, format, args);
    va_end(args);
    if (written < 0) {
        buf->failed = true;
        return false;
    }
    buf->size += length;
    return true;
}

void box_buf_move(box_buf_t *dst, box_buf_t *src) {
    if (dst == NULL || src == NULL) {
        return;
    }
    box_buf_free(dst);
    *dst = *src;
    src->data = NULL;
    src->size = 0;
    src->capacity = 0;
    src->failed = false;
}

const char *box_buf_cstr(box_buf_t *buf) {
    if (buf == NULL) {
        return "";
    }
    if (buf->failed) {
        return "";
    }
    if (!box_buf_reserve(buf, 1)) {
        return "";
    }
    buf->data[buf->size] = '\0';
    return (const char *)buf->data;
}

uint8_t *box_buf_release(box_buf_t *buf, size_t *size) {
    if (buf == NULL) {
        if (size != NULL) {
            *size = 0;
        }
        return NULL;
    }
    uint8_t *data = buf->data;
    if (size != NULL) {
        *size = buf->failed ? 0 : buf->size;
    }
    if (buf->failed) {
        // 失败时内容不可信：直接丢掉，别把半截缓冲区交给调用方。
        free(data);
        data = NULL;
    }
    buf->data = NULL;
    buf->size = 0;
    buf->capacity = 0;
    buf->failed = false;
    return data;
}

// ---------------------------------------------------------------------------
// box_strset_t
// ---------------------------------------------------------------------------

// FNV-1a：够用、无随机种子、跨进程一致（域名只在本进程内比较，不需要抗碰撞）。
static size_t strset_hash(const char *key) {
    size_t hash = 2166136261u;
    while (*key != '\0') {
        hash ^= (size_t)(unsigned char)*key;
        hash *= 16777619u;
        ++key;
    }
    return hash;
}

void box_strset_init(box_strset_t *set) {
    if (set == NULL) {
        return;
    }
    memset(set, 0, sizeof(*set));
}

void box_strset_destroy(box_strset_t *set) {
    if (set == NULL) {
        return;
    }
    free(set->keys);
    free(set->used);
    if (set->lock != NULL) {
        pthread_mutex_destroy(set->lock);
        free(set->lock);
    }
    memset(set, 0, sizeof(*set));
}

static char *strset_slot(box_strset_t *set, size_t index) {
    return set->keys + index * BOX_STRSET_MAX_KEY;
}

// 扩容并重排。返回 false 表示 OOM（旧表保持不变）。
static bool strset_grow(box_strset_t *set, size_t new_slots) {
    char *keys = (char *)calloc(new_slots, BOX_STRSET_MAX_KEY);
    if (keys == NULL) {
        return false;
    }
    uint8_t *used = (uint8_t *)calloc(new_slots, 1);
    if (used == NULL) {
        free(keys);
        return false;
    }

    const size_t mask = new_slots - 1;
    for (size_t i = 0; i < set->slots; ++i) {
        if (set->used[i] == 0) {
            continue;
        }
        const char *key = strset_slot(set, i);
        size_t index = strset_hash(key) & mask;
        while (used[index] != 0) {
            index = (index + 1) & mask;
        }
        used[index] = 1;
        memcpy(keys + index * BOX_STRSET_MAX_KEY, key, BOX_STRSET_MAX_KEY);
    }

    free(set->keys);
    free(set->used);
    set->keys = keys;
    set->used = used;
    set->slots = new_slots;
    return true;
}

// 返回命中的槽位下标；未命中返回 SIZE_MAX（并在 search 里给出首个空槽）。
static size_t strset_lookup(const box_strset_t *set, const char *key, size_t *free_slot) {
    if (set->slots == 0) {
        if (free_slot != NULL) {
            *free_slot = 0;
        }
        return SIZE_MAX;
    }
    const size_t mask = set->slots - 1;
    size_t index = strset_hash(key) & mask;
    size_t first_free = SIZE_MAX;
    for (;;) {
        if (set->used[index] == 0) {
            if (first_free == SIZE_MAX) {
                first_free = index;
            }
            if (free_slot != NULL) {
                *free_slot = first_free;
            }
            return SIZE_MAX;
        }
        if (strncmp(set->keys + index * BOX_STRSET_MAX_KEY, key, BOX_STRSET_MAX_KEY) == 0) {
            return index;
        }
        index = (index + 1) & mask;
        // 全表只有一个空位也没有时不会死循环：装载因子控制在 1/2 以下。
        if (index == (strset_hash(key) & mask) && first_free == SIZE_MAX) {
            if (free_slot != NULL) {
                *free_slot = SIZE_MAX;
            }
            return SIZE_MAX;
        }
    }
}

bool box_strset_add(box_strset_t *set, const char *key) {
    if (set == NULL || key == NULL) {
        return false;
    }
    if (strlen(key) >= BOX_STRSET_MAX_KEY) {
        return false;
    }

    size_t free_slot = SIZE_MAX;
    if (strset_lookup(set, key, &free_slot) != SIZE_MAX) {
        return false;
    }
    // 装载因子到 1/2 就扩容，保证 strset_lookup 有充足空位。
    if (set->slots == 0 || (set->count + 1) * 2 >= set->slots) {
        const size_t next = set->slots == 0 ? BOX_STRSET_MIN_SLOTS : set->slots * 2;
        if (!strset_grow(set, next)) {
            return false;
        }
    }

    size_t slot = SIZE_MAX;
    if (strset_lookup(set, key, &slot) != SIZE_MAX || slot == SIZE_MAX) {
        return false;
    }
    memcpy(set->keys + slot * BOX_STRSET_MAX_KEY, key, strlen(key) + 1);
    set->used[slot] = 1;
    ++set->count;
    return true;
}

bool box_strset_contains(const box_strset_t *set, const char *key) {
    if (set == NULL || key == NULL || set->slots == 0) {
        return false;
    }
    return strset_lookup(set, key, NULL) != SIZE_MAX;
}

void box_strset_clear(box_strset_t *set) {
    if (set == NULL) {
        return;
    }
    if (set->used != NULL) {
        memset(set->used, 0, set->slots);
    }
    set->count = 0;
}

static pthread_mutex_t *strset_ensure_lock(box_strset_t *set) {
    if (set->lock != NULL) {
        return set->lock;
    }
    // 惰性创建本身不是原子的：现有用法都在单线程初始化阶段首次 add。
    pthread_mutex_t *lock = (pthread_mutex_t *)calloc(1, sizeof(*lock));
    if (lock == NULL) {
        return NULL;
    }
    if (pthread_mutex_init(lock, NULL) != 0) {
        free(lock);
        return NULL;
    }
    set->lock = lock;
    return lock;
}

bool box_strset_add_locked(box_strset_t *set, const char *key) {
    if (set == NULL) {
        return false;
    }
    pthread_mutex_t *lock = strset_ensure_lock(set);
    if (lock == NULL) {
        return false;
    }
    pthread_mutex_lock(lock);
    const bool added = box_strset_add(set, key);
    pthread_mutex_unlock(lock);
    return added;
}

bool box_strset_contains_locked(box_strset_t *set, const char *key) {
    if (set == NULL) {
        return false;
    }
    pthread_mutex_t *lock = strset_ensure_lock(set);
    if (lock == NULL) {
        return false;
    }
    pthread_mutex_lock(lock);
    const bool found = box_strset_contains(set, key);
    pthread_mutex_unlock(lock);
    return found;
}

bool box_strset_pop(box_strset_t *set, char *out, size_t capacity) {
    if (set == NULL || out == NULL || capacity == 0 || set->count == 0) {
        return false;
    }
    for (size_t i = 0; i < set->slots; ++i) {
        if (set->used[i] == 0) {
            continue;
        }
        const char *key = set->keys + i * BOX_STRSET_MAX_KEY;
        const size_t length = strlen(key);
        if (length >= capacity) {
            memcpy(out, key, capacity - 1);
            out[capacity - 1] = '\0';
        } else {
            memcpy(out, key, length + 1);
        }
        set->used[i] = 0;
        --set->count;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// box_name_list_t
// ---------------------------------------------------------------------------

void box_name_list_bind(box_name_list_t *list, char *storage, size_t count_capacity,
                        size_t item_capacity) {
    if (list == NULL) {
        return;
    }
    list->items = storage;
    list->count = 0;
    list->count_capacity = storage != NULL ? count_capacity : 0;
    list->item_capacity = storage != NULL ? item_capacity : 0;
    list->owned = false;
    if (list->items != NULL) {
        memset(list->items, 0, list->count_capacity * list->item_capacity);
    }
}

bool box_name_list_acquire(box_name_list_t *list, size_t count_capacity, size_t item_capacity) {
    if (list == NULL) {
        return false;
    }
    if (count_capacity == 0 || item_capacity == 0) {
        box_name_list_release(list);
        list->count_capacity = count_capacity;
        list->item_capacity = item_capacity;
        return true;
    }
    if (list->owned && list->items != NULL && list->count_capacity == count_capacity &&
        list->item_capacity == item_capacity) {
        box_name_list_clear(list);
        return true;
    }
    if (count_capacity > SIZE_MAX / item_capacity) {
        return false;
    }
    char *items = (char *)calloc(count_capacity, item_capacity);
    if (items == NULL) {
        return false;
    }
    box_name_list_release(list);
    list->items = items;
    list->count = 0;
    list->count_capacity = count_capacity;
    list->item_capacity = item_capacity;
    list->owned = true;
    return true;
}

void box_name_list_release(box_name_list_t *list) {
    if (list == NULL) {
        return;
    }
    if (list->owned) {
        free(list->items);
    }
    memset(list, 0, sizeof(*list));
}

void box_name_list_clear(box_name_list_t *list) {
    if (list == NULL) {
        return;
    }
    list->count = 0;
}

bool box_name_list_push_span(box_name_list_t *list, const char *text, size_t length) {
    if (list == NULL || text == NULL) {
        return false;
    }
    if (list->count >= list->count_capacity) {
        return false;
    }
    // 超长不截断：静默截断会让隐藏名单悄悄少一个字符，隐藏失效比失败更难查。
    if (length >= list->item_capacity) {
        return false;
    }
    char *slot = list->items + list->count * list->item_capacity;
    memcpy(slot, text, length);
    slot[length] = '\0';
    ++list->count;
    return true;
}

bool box_name_list_push(box_name_list_t *list, const char *text) {
    if (text == NULL) {
        return false;
    }
    return box_name_list_push_span(list, text, strlen(text));
}

const char *box_name_list_at(const box_name_list_t *list, size_t index) {
    if (list == NULL || list->items == NULL || index >= list->count) {
        return NULL;
    }
    return list->items + index * list->item_capacity;
}

size_t box_name_list_count(const box_name_list_t *list) {
    return list == NULL ? 0 : list->count;
}

size_t box_name_list_copy(box_name_list_t *dst, const box_name_list_t *src) {
    if (dst == NULL || src == NULL) {
        return 0;
    }
    const size_t limit = dst->count_capacity < src->count ? dst->count_capacity : src->count;
    size_t written = 0;
    for (size_t i = 0; i < limit; ++i) {
        const char *name = box_name_list_at(src, i);
        if (name == NULL || !box_name_list_push(dst, name)) {
            break;
        }
        ++written;
    }
    return written;
}

bool box_name_list_contains(const box_name_list_t *list, const char *text) {
    if (list == NULL || text == NULL) {
        return false;
    }
    for (size_t i = 0; i < list->count; ++i) {
        if (strcmp(box_name_list_at(list, i), text) == 0) {
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// box_ptr_list_t
// ---------------------------------------------------------------------------

bool box_ptr_list_push(box_ptr_list_t *list, void *item) {
    if (list == NULL) {
        return false;
    }
    if (list->count < list->capacity) {
        list->items[list->count++] = item;
        return true;
    }
    const size_t next = list->capacity == 0 ? 8 : list->capacity * 2;
    if (next > SIZE_MAX / sizeof(void *)) {
        return false;
    }
    void **items = (void **)realloc(list->items, next * sizeof(void *));
    if (items == NULL) {
        return false;
    }
    list->items = items;
    list->capacity = next;
    list->items[list->count++] = item;
    return true;
}

void box_ptr_list_remove_at(box_ptr_list_t *list, size_t index) {
    if (list == NULL || index >= list->count) {
        return;
    }
    // 保持顺序：现有用法按插入序扫描，换位删除会改变行为。
    if (index + 1 < list->count) {
        memmove(list->items + index, list->items + index + 1,
                (list->count - index - 1) * sizeof(void *));
    }
    --list->count;
}

void box_ptr_list_clear(box_ptr_list_t *list) {
    if (list == NULL) {
        return;
    }
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}
