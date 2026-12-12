#ifndef BOX_COMMON_CONTAINERS_H
#define BOX_COMMON_CONTAINERS_H

// 替代 std::string / std::vector / std::unordered_set 的最小容器集。
//
// 全部是纯 C、可 malloc、无异常。不追求通用性：只覆盖本仓库出现的用法
// （字节流、字符串表、名字清单、去重集合）。

#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

// ---------------------------------------------------------------------------
// box_buf_t：可增长字节缓冲。替代 std::vector<uint8_t> 与可增长的 std::string。
//
// 空缓冲是合法的零值：{NULL, 0, 0}。读取侧只用 data / size，写入侧只走 append。
// 追加失败（OOM 或超过上限）时置 failed 并保持已写入内容不变，调用方用
// box_buf_ok() 一次性检查。
// ---------------------------------------------------------------------------
typedef struct box_buf {
    uint8_t *data;
    size_t size;
    size_t capacity;
    bool failed;
} box_buf_t;

#define BOX_BUF_INIT {NULL, 0, 0, false}

void box_buf_free(box_buf_t *buf);
void box_buf_reset(box_buf_t *buf);
bool box_buf_ok(const box_buf_t *buf);

// 预留容量。失败时置 failed。
bool box_buf_reserve(box_buf_t *buf, size_t additional);

bool box_buf_append(box_buf_t *buf, const void *data, size_t size);
bool box_buf_append_byte(box_buf_t *buf, uint8_t value);
bool box_buf_append_cstr(box_buf_t *buf, const char *text);
bool box_buf_append_fmt(box_buf_t *buf, const char *format, ...);

// 移动语义：把 src 的内容交给 dst，src 归零。用于 build_message() 这类返回。
void box_buf_move(box_buf_t *dst, box_buf_t *src);

// 把内容当 C 字符串用（追加一个 '\0'，不计入 size）。返回 data 或 ""。
const char *box_buf_cstr(box_buf_t *buf);

// 所有权转移：调用方接手 data 并用 free() 释放。
uint8_t *box_buf_release(box_buf_t *buf, size_t *size);

// ---------------------------------------------------------------------------
// box_strset_t：开放寻址哈希集合，成员是定长 C 字符串。
// 替代 std::unordered_set<std::string>（只用到 insert / contains / clear）。
//
// 键在插入时被复制进内部存储，上限 BOX_STRSET_MAX_KEY 字节（超长键被拒绝）。
// 删除不支持：现有用法只需要「查到过就不再重复扫描」，因此没有 tombstone。
// ---------------------------------------------------------------------------
#define BOX_STRSET_MAX_KEY 256
#define BOX_STRSET_MIN_SLOTS 64

typedef struct box_strset {
    char *keys;       // slots * BOX_STRSET_MAX_KEY
    uint8_t *used;    // slots
    size_t slots;     // 恒为 2 的幂
    size_t count;
    pthread_mutex_t *lock;  // 惰性创建；NULL 表示无锁使用
} box_strset_t;

void box_strset_init(box_strset_t *set);
void box_strset_destroy(box_strset_t *set);

// 非线程安全版本（调用方自己加锁）。
bool box_strset_add(box_strset_t *set, const char *key);
bool box_strset_contains(const box_strset_t *set, const char *key);
void box_strset_clear(box_strset_t *set);

// 线程安全版本：内部持一把按需初始化的锁（惰性，首次 add 时创建）。
bool box_strset_add_locked(box_strset_t *set, const char *key);
bool box_strset_contains_locked(box_strset_t *set, const char *key);

// 取走一个元素（用于 --out），返回 false 表示空集。不缩小表。
bool box_strset_pop(box_strset_t *set, char *out, size_t capacity);

// ---------------------------------------------------------------------------
// box_name_list_t：定长字符串表。替代 std::vector<std::string> 在名单场景的用法
// （隐藏名单 / 自身库名单 / shim 名单 / 自有目录）。
//
// 条目定长、条数定长：两者正好是线格式的上限，因此这份结构可以整体编码进消息。
// 两种用法：
//   * 调用方提供存储 —— box_name_list_bind()；
//   * 按上限惰性分配 —— box_name_list_acquire(list, count_cap, item_cap)，用
//     box_name_list_release() 归还。
// ---------------------------------------------------------------------------
typedef struct box_name_list {
    char *items;     // count_capacity * item_capacity
    size_t count;
    size_t count_capacity;
    size_t item_capacity;
    bool owned;      // true = items 由本表 malloc，release 时 free
} box_name_list_t;

#define BOX_NAME_LIST_INIT {NULL, 0, 0, 0, false}

// 绑定一块调用方提供的内存。内存布局：count_capacity * item_capacity 字节。
void box_name_list_bind(box_name_list_t *list, char *storage, size_t count_capacity,
                        size_t item_capacity);

// 按上限分配存储（已分配且容量足够时直接复用并清零）。
bool box_name_list_acquire(box_name_list_t *list, size_t count_capacity, size_t item_capacity);
void box_name_list_release(box_name_list_t *list);

void box_name_list_clear(box_name_list_t *list);

// push：字符串超长或表满返回 false（不截断，避免静默改变语义）。
bool box_name_list_push(box_name_list_t *list, const char *text);
bool box_name_list_push_span(box_name_list_t *list, const char *text, size_t length);

const char *box_name_list_at(const box_name_list_t *list, size_t index);
size_t box_name_list_count(const box_name_list_t *list);

// 拷贝一份（目标必须已经 acquire 好容量）。返回写入的条数。
size_t box_name_list_copy(box_name_list_t *dst, const box_name_list_t *src);

// 是否包含（写法归一由调用方负责，这里只做精确比较）。
bool box_name_list_contains(const box_name_list_t *list, const char *text);

// ---------------------------------------------------------------------------
// box_ptr_list_t：指针数组。替代 std::vector<T*> 场景（pending 队列、区间表等）。
// ---------------------------------------------------------------------------
typedef struct box_ptr_list {
    void **items;
    size_t count;
    size_t capacity;
} box_ptr_list_t;

#define BOX_PTR_LIST_INIT {NULL, 0, 0}

bool box_ptr_list_push(box_ptr_list_t *list, void *item);
void box_ptr_list_remove_at(box_ptr_list_t *list, size_t index);
void box_ptr_list_clear(box_ptr_list_t *list);

#ifdef __cplusplus
}
#endif

#endif  // BOX_COMMON_CONTAINERS_H
