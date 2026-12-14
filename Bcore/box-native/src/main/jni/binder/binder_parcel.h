#ifndef BOX_BINDER_BINDER_PARCEL_H
#define BOX_BINDER_BINDER_PARCEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// binder 层：事务头解析与 Parcel 只读访问。
//
// 这里是整个 binder 拦截里唯一需要「看懂 libbinder 内存布局」的地方。目标只有一个：
// 从 transact 拿到的 const Parcel& 上，用**纯字节**方式解出 AIDL 事务头
// （strictModePolicy / workSourceUid / 协议标记 + 接口描述符），绝不碰 Parcel 的
// 读写指针 —— 原函数的 writeTransactionData() 用的是
// `ipcDataSize() == max(mDataSize, mDataPos)`，指针被我们挪过就会送出错长度。
//
// 为什么走字节而不是 Parcel::readInt32 / readString16：那些接口会推进 mDataPos。
// 我们只是「顺路看一眼」，看一眼就改动调用方的事务是绝对不能接受的。

// 描述符最大长度（含结尾 '\0'）。AIDL 描述符是 Java 全限定接口名，实测最长的
// framework 接口在 60 字节上下；96 留足余量，同时保证下面那张表是定长静态数据。
#define BOX_BINDER_MAX_DESCRIPTOR 96

// 非 RPC 事务的前置信封：三个 int32。
//   int32 strictModePolicy
//   int32 callingWorkSourceUid
//   int32 kHeader（'SYST' 系统 / 'VNDR' VNDK；见 Parcel::writeInterfaceToken）
#define BOX_BINDER_ENVELOPE_SIZE 12

// 信封 + String16 的长度字段。
#define BOX_BINDER_HEADER_SIZE 16

// 解析结果。
typedef struct box_binder_transaction_header {
    int32_t strict_mode_policy;
    int32_t work_source_uid;
    uint32_t protocol;                                  // 'SYST' 或 'VNDR'
    char descriptor[BOX_BINDER_MAX_DESCRIPTOR];         // NUL 结尾，纯 ASCII
    size_t descriptor_chars;                            // 不含结尾 '\0'
    size_t args_offset;                                 // 第一个参数相对 data 的偏移
} box_binder_transaction_header_t;

// 解析 libbinder 里 Parcel 的只读访问器（data / dataSize）。幂等。
//
// 这两个符号都在 libbinder 的 version script 里（.dynsym 可见），所以走
// box_xdl_sym_export 就够，不需要 dsym 的 .symtab 兜底。libbinder.so 没加载时返回
// false 并打一条 WARN：进程里没有 binder 就不可能装这条拦截。
bool box_binder_parcel_resolve(void);

// 只读访问器。parcel 为 NULL 时返回 NULL / 0。
//
// 注意 dataSize() 的语义是 max(mDataSize, mDataPos)，与 writeTransactionData 送出的
// 长度完全一致 —— 这正是我们要的「这份事务实际有多少字节」。
const uint8_t *box_binder_parcel_data(const void *parcel);
size_t box_binder_parcel_size(const void *parcel);

// 读写位置（mDataPos）。只用于「交给 Java 解码前存一份、直通前还原」，本层自己
// 从不主动挪它 —— setDataPosition 还会顺带清空 mNextObjectHint / mObjectsSorted，
// 越少调越好。
size_t box_binder_parcel_position(const void *parcel);
void box_binder_parcel_set_position(const void *parcel, size_t position);

// 解析事务头。data 可以是为 NULL / size 为 0 的空 Parcel（BpBinder 的
// INTERFACE_TRANSACTION 就是这种），此时返回 false，调用方必须原样直通。
//
// 返回 false 的所有情形都只是「这不是一条我们能认出的 AIDL 事务」：
//   - 空 Parcel、长度不够放下信封；
//   - 第三个 int32 既不是 'SYST' 也不是 'VNDR'（RPC / 手写 Parcel）；
//   - 描述符长度越界，或描述符里出现非 ASCII 字符；
//   - 长度字段声称的字节数超出 dataSize，或结尾没有 writeString16 保证的 '\0'。
bool box_binder_parse_header(const uint8_t *data, size_t size,
                             box_binder_transaction_header_t *out);

#ifdef __cplusplus
}
#endif

#endif  // BOX_BINDER_BINDER_PARCEL_H
