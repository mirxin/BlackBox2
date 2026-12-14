#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "binder/binder_parcel.h"

#include <string.h>

#include "common/xdl-bridge.h"
#include "log.h"

// C: 旧实现若用 C++ 会是 `static ParcelAccessor g_accessor;` 之类带成员函数指针的
// 结构体；C 里只留两个裸函数指针，解析成功后不再变化。

typedef const uint8_t *(*box_binder_parcel_data_fn)(const void *);
typedef size_t (*box_binder_parcel_size_fn)(const void *);
typedef size_t (*box_binder_parcel_position_fn)(const void *);
typedef void (*box_binder_parcel_set_position_fn)(const void *, size_t);

#define SYMBOL_PARCEL_DATA "_ZNK7android6Parcel4dataEv"
#define SYMBOL_PARCEL_DATA_SIZE "_ZNK7android6Parcel8dataSizeEv"
#define SYMBOL_PARCEL_DATA_POSITION "_ZNK7android6Parcel12dataPositionEv"
#define SYMBOL_PARCEL_SET_DATA_POSITION "_ZNK7android6Parcel15setDataPositionEm"

static box_binder_parcel_data_fn g_parcel_data = NULL;
static box_binder_parcel_size_fn g_parcel_size = NULL;
static box_binder_parcel_position_fn g_parcel_position = NULL;
static box_binder_parcel_set_position_fn g_parcel_set_position = NULL;

// B_PACK_CHARS：libbinder 的 IBinder.h 里自己定义了一份（不引内核头），这里照抄。
#define BOX_BINDER_PACK_CHARS(c1, c2, c3, c4)                       \
    ((((uint32_t) (c1)) << 24) | (((uint32_t) (c2)) << 16) |        \
     (((uint32_t) (c3)) << 8) | ((uint32_t) (c4)))

#define BOX_BINDER_PROTOCOL_SYSTEM BOX_BINDER_PACK_CHARS('S', 'Y', 'S', 'T')
#define BOX_BINDER_PROTOCOL_VENDOR BOX_BINDER_PACK_CHARS('V', 'N', 'D', 'R')

bool box_binder_parcel_resolve(void) {
    if (g_parcel_data != NULL && g_parcel_size != NULL && g_parcel_position != NULL &&
        g_parcel_set_position != NULL) {
        return true;
    }

    // libbinder.so 在 ART 进程里必然已加载（Zygote 起就 DT_NEEDED），所以不需要
    // XDL_TRY_FORCE_LOAD —— 那会真的 dlopen 并执行构造函数。
    void *handle = box_xdl_open("libbinder.so", XDL_DEFAULT);
    if (handle == NULL) {
        LOGW("binder: libbinder.so is not loaded; binder interception unavailable");
        return false;
    }

    box_binder_parcel_data_fn data_fn =
            (box_binder_parcel_data_fn) box_xdl_sym_export(handle, SYMBOL_PARCEL_DATA, NULL);
    box_binder_parcel_size_fn size_fn =
            (box_binder_parcel_size_fn) box_xdl_sym_export(handle, SYMBOL_PARCEL_DATA_SIZE, NULL);
    box_binder_parcel_position_fn position_fn = (box_binder_parcel_position_fn)
            box_xdl_sym_export(handle, SYMBOL_PARCEL_DATA_POSITION, NULL);
    box_binder_parcel_set_position_fn set_position_fn = (box_binder_parcel_set_position_fn)
            box_xdl_sym_export(handle, SYMBOL_PARCEL_SET_DATA_POSITION, NULL);
    // 句柄来自进程级缓存，不 close：libbinder 活到进程结束，关掉只是白白让下次解析
    // 重新扫一遍 linker 表。

    if (data_fn == NULL || size_fn == NULL || position_fn == NULL ||
        set_position_fn == NULL) {
        LOGE("binder: Parcel accessors missing (data=%p dataSize=%p dataPosition=%p "
             "setDataPosition=%p); "
             "binder interception unavailable",
             (void *) data_fn, (void *) size_fn, (void *) position_fn,
             (void *) set_position_fn);
        return false;
    }

    g_parcel_data = data_fn;
    g_parcel_size = size_fn;
    g_parcel_position = position_fn;
    g_parcel_set_position = set_position_fn;
    return true;
}

const uint8_t *box_binder_parcel_data(const void *parcel) {
    if (parcel == NULL || g_parcel_data == NULL) {
        return NULL;
    }
    return g_parcel_data(parcel);
}

size_t box_binder_parcel_size(const void *parcel) {
    if (parcel == NULL || g_parcel_size == NULL) {
        return 0;
    }
    return g_parcel_size(parcel);
}

size_t box_binder_parcel_position(const void *parcel) {
    if (parcel == NULL || g_parcel_position == NULL) {
        return 0;
    }
    return g_parcel_position(parcel);
}

void box_binder_parcel_set_position(const void *parcel, size_t position) {
    if (parcel == NULL || g_parcel_set_position == NULL) {
        return;
    }
    g_parcel_set_position(parcel, position);
}

static int32_t read_int32(const uint8_t *bytes) {
    int32_t value;
    // Parcel 的字节序就是本机字节序（libbinder 不做转换），memcpy 最稳，也避开
    // 对齐假设 —— mData 只保证 4 字节对齐，这里按 4 偏移取，但不要 UB。
    memcpy(&value, bytes, sizeof(value));
    return value;
}

static uint32_t read_uint32(const uint8_t *bytes) {
    uint32_t value;
    memcpy(&value, bytes, sizeof(value));
    return value;
}

static size_t align4(size_t value) {
    return (value + 3u) & ~(size_t) 3u;
}

bool box_binder_parse_header(const uint8_t *data, size_t size,
                             box_binder_transaction_header_t *out) {
    if (out == NULL) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    if (data == NULL || size < BOX_BINDER_HEADER_SIZE) {
        return false;
    }

    const uint32_t protocol = read_uint32(data + 8);
    if (protocol != BOX_BINDER_PROTOCOL_SYSTEM && protocol != BOX_BINDER_PROTOCOL_VENDOR) {
        // 不是 writeInterfaceToken 写的信封：RPC 事务、手写 Parcel、或对端是别的
        // libbinder 版本。一律不认。
        return false;
    }

    const int32_t chars = read_int32(data + BOX_BINDER_ENVELOPE_SIZE);
    if (chars <= 0 || (size_t) chars >= BOX_BINDER_MAX_DESCRIPTOR) {
        return false;
    }

    const size_t text_bytes = (size_t) chars * sizeof(uint16_t);
    // writeString16 的布局：int32 长度（已在 12 偏移） + len*2 字符 + 2 字节 '\0'，
    // 然后 finishWrite 补到 4 字节对齐。
    const size_t tail = BOX_BINDER_HEADER_SIZE + text_bytes + sizeof(uint16_t);
    if (tail > size) {
        return false;
    }
    const size_t args_offset = align4(tail);
    if (args_offset > size) {
        return false;
    }

    const uint8_t *text = data + BOX_BINDER_HEADER_SIZE;
    // 结尾必须是 writeString16 写的 char16_t 0。不是的话说明长度字段本身是错的，
    // 继续往下读只会读到别的 int32 的中段。
    if (text[text_bytes] != 0 || text[text_bytes + 1] != 0) {
        return false;
    }

    for (size_t i = 0; i < (size_t) chars; ++i) {
        const uint8_t low = text[i * 2];
        const uint8_t high = text[i * 2 + 1];
        // 描述符是 Java 接口名，纯 ASCII。出现高位字节说明这不是接口令牌。
        if (high != 0 || low == 0 || low >= 0x80u) {
            return false;
        }
        out->descriptor[i] = (char) low;
    }
    out->descriptor[chars] = '\0';

    out->strict_mode_policy = read_int32(data + 0);
    out->work_source_uid = read_int32(data + 4);
    out->protocol = protocol;
    out->descriptor_chars = (size_t) chars;
    out->args_offset = args_offset;
    return true;
}
