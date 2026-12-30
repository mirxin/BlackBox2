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
 
#include <android/log.h>
#include <jni.h>
#include <unistd.h>

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// 两端共用的协议 / 函数表仍在 Bcore/box-native/src/main/jni/link/，按裸名引用
#include "config/config.h"
#include "link/link.h"
// service 侧实现在本模块的 link/ 子目录
#include "link/link_service.h"

// 宿主 :black 进程的 link JNI 入口（libbmlink.so）。
//
// 这一层只做「Java 字符串 ↔ 定长结构」的搬运，策略都在 link/link_service.c 里：
//   * 监听 AF_UNIX 抽象命名空间，任何被 LD_PRELOAD 的进程都能注册（不论有没有 ART）；
//   * pid → 虚拟应用身份由 Java 侧解析（BProcessManager.findProcessByPid），
//     native 通过下面两个回调反查；
//   * 下发 / 自杀 / 反向调用都是 native 直接完成，不经过 Java。
//
// 所有方法在 socket 起不来时安全降级：返回空 / 0 / false，不抛异常。
//
// C: 旧实现是 C++ 的匿名 namespace + `extern "C" {}` 导出块，C 里没有 namespace，
//    内部辅助函数全部加 static，对外只剩 Java_* 与 JNI_OnLoad。
//    JNI 的调用方式从 `env->Xxx(...)` 改成 `(*env)->Xxx(env, ...)`。
//    std::vector<std::string> -> box_name_list_t，std::vector<uint8_t> -> box_buf_t。
//    **导出符号一个字母都没改** —— Java 侧按名字绑定（javah 生成的规则：
//    '_' → "_1"），改名就等于丢方法。

#define BOX_LINK_LOG_TAG "LinkJNI"

// Java 侧的桥接类（全局引用 + 六个方法 id）。
//
// C: 旧实现是 `static JavaBridge *instance = new JavaBridge();`（heap-new 且不析构）。
//    C 里用文件作用域静态对象：静态存储期天然零初始化，也天然不析构 —— 语义一致，
//    还省掉一次 new 失败的可能。
typedef struct java_bridge {
    JavaVM *vm;
    jclass clazz;  // global ref
    jmethodID resolve_client;
    jmethodID resolve_config;
    jmethodID resolve_by_vpid;
    jmethodID resolve_child;
    jmethodID client_gone;
    bool installed;
} java_bridge_t;

// heap-new 且不析构：宿主进程只活一份，进程退出由内核回收。
static java_bridge_t g_bridge;

static const char *const g_link_native_class = "xin/micro/blackbox/server/link/LinkNative";

static java_bridge_t *bridge(void) {
    return &g_bridge;
}

static JNIEnv *attach_env(JavaVM *vm) {
    if (vm == NULL) {
        return NULL;
    }
    JNIEnv *env = NULL;
    const jint status = (*vm)->GetEnv(vm, (void **) &env, JNI_VERSION_1_6);
    if (status == JNI_OK) {
        return env;
    }
    if (status != JNI_EDETACHED) {
        return NULL;
    }
    // C: 旧实现写的是 `vm->AttachCurrentThread(&env, nullptr)`。C 里 JNIEnv 是
    //    `const struct JNINativeInterface*`，所以参数正好是 `JNIEnv**` —— 不能像
    //    C++ 那样强转成 `void**`（那样 clang 会报 incompatible pointer types）。
    //    GetEnv 相反，它的形参确实是 void**，保持强转。
    if ((*vm)->AttachCurrentThread(vm, &env, NULL) != JNI_OK) {
        return NULL;
    }
    return env;
}

static void copy_java_string(JNIEnv *env, jstring value, char *out, size_t capacity) {
    out[0] = '\0';
    if (value == NULL || capacity == 0) {
        return;
    }
    const char *chars = (*env)->GetStringUTFChars(env, value, NULL);
    if (chars == NULL) {
        return;
    }
    box_link_copy_truncated(out, capacity, chars);
    (*env)->ReleaseStringUTFChars(env, value, chars);
}

static jstring array_field(JNIEnv *env, jobjectArray array, jsize index) {
    return (jstring) (*env)->GetObjectArrayElement(env, array, index);
}

static void copy_java_number(JNIEnv *env, jstring value, int32_t *out) {
    if (value == NULL || out == NULL) {
        return;
    }
    const char *chars = (*env)->GetStringUTFChars(env, value, NULL);
    if (chars == NULL) {
        return;
    }
    *out = (int32_t) atoi(chars);
    (*env)->ReleaseStringUTFChars(env, value, chars);
}

// C: 旧实现是 `atoi(std::string(fields[i], lengths[i]).c_str())` —— 先构造一个临时
//    std::string 再取 c_str()。C 里没有临时字符串对象，这里按 atoi 的语义（跳过前导
//    空白、可选正负号、读到第一个非数字为止）直接解析一段「指针 + 长度」的字节，
//    不额外分配。
static int32_t span_to_int32(const char *text, size_t length) {
    if (text == NULL || length == 0) {
        return 0;
    }
    size_t index = 0;
    while (index < length && isspace((unsigned char) text[index])) {
        ++index;
    }
    bool negative = false;
    if (index < length && (text[index] == '+' || text[index] == '-')) {
        negative = text[index] == '-';
        ++index;
    }
    long long value = 0;
    while (index < length && text[index] >= '0' && text[index] <= '9') {
        value = value * 10 + (long long) (text[index] - '0');
        ++index;
    }
    return (int32_t) (negative ? -value : value);
}

// C: 旧实现返回 std::vector<std::string>；C 里改成往调用方已经 acquire 好的
//    box_name_list_t 里追加。语义逐条对应：
//      * array == NULL            -> 什么都不追加（旧实现返回空 vector）
//      * 元素为 NULL              -> 追加一个空串（旧实现 emplace_back()）
//      * GetStringUTFChars 失败   -> 跳过这一条（旧实现同样不 push）
//      * 超出表的条数 / 单条长度上限 -> 丢弃并告警（定长表的硬约束，见报告说明）
static void fill_name_list(JNIEnv *env, jobjectArray array, box_name_list_t *list) {
    if (array == NULL || list == NULL) {
        return;
    }
    const jsize count = (*env)->GetArrayLength(env, array);
    for (jsize i = 0; i < count; ++i) {
        jstring element = (jstring) (*env)->GetObjectArrayElement(env, array, i);
        if (element == NULL) {
            if (!box_name_list_push(list, "")) {
                __android_log_print(ANDROID_LOG_WARN, BOX_LINK_LOG_TAG,
                                    "dropping an empty list entry beyond the quota");
            }
            continue;
        }
        const char *chars = (*env)->GetStringUTFChars(env, element, NULL);
        if (chars != NULL) {
            if (!box_name_list_push(list, chars)) {
                __android_log_print(ANDROID_LOG_WARN, BOX_LINK_LOG_TAG,
                                    "dropping the over-quota entry \"%s\"", chars);
            }
            (*env)->ReleaseStringUTFChars(env, element, chars);
        }
        (*env)->DeleteLocalRef(env, element);
    }
}

static jbyteArray to_byte_array(JNIEnv *env, const box_buf_t *data) {
    const jsize size = (jsize) data->size;
    jbyteArray result = (*env)->NewByteArray(env, size);
    if (result != NULL && data->size > 0) {
        (*env)->SetByteArrayRegion(env, result, 0, size, (const jbyte *) data->data);
    }
    return result;
}

// C: 旧实现返回 std::vector<uint8_t>；C 里填进 box_buf_t（调用方负责 free）。
static void to_byte_buffer(JNIEnv *env, jbyteArray array, box_buf_t *out) {
    if (array == NULL || out == NULL) {
        return;
    }
    const jsize size = (*env)->GetArrayLength(env, array);
    if (size <= 0) {
        return;
    }
    if (!box_buf_reserve(out, (size_t) size)) {
        return;
    }
    (*env)->GetByteArrayRegion(env, array, 0, size, (jbyte *) out->data);
    out->size = (size_t) size;
}

static void clear_exception(JNIEnv *env) {
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionDescribe(env);
        (*env)->ExceptionClear(env);
    }
}

// Java 侧 LinkNative.resolveClient(int pid) 返回
// "vuid,userId,packageName,processName"，不属于虚拟应用时返回 null。
//
// 在 socket 读线程上被调用：必须快（一次 map 查找），不能阻塞。
static bool java_resolve_client(int32_t pid, box_link_client_info_t *info) {
    java_bridge_t *java = bridge();
    if (!java->installed || java->resolve_client == NULL) {
        return false;
    }
    JNIEnv *env = attach_env(java->vm);
    if (env == NULL) {
        return false;
    }
    jstring resolved = (jstring) (*env)->CallStaticObjectMethod(
            env, java->clazz, java->resolve_client, (jint) pid);
    if ((*env)->ExceptionCheck(env)) {
        clear_exception(env);
        return false;
    }
    if (resolved == NULL) {
        return false;
    }
    const char *chars = (*env)->GetStringUTFChars(env, resolved, NULL);
    if (chars == NULL) {
        (*env)->DeleteLocalRef(env, resolved);
        return false;
    }
    // 手工按逗号切 4 段：包名与进程名不会带逗号，够用且不用再开 Java 数组。
    const char *fields[4] = {NULL, NULL, NULL, NULL};
    size_t lengths[4] = {0, 0, 0, 0};
    const char *cursor = chars;
    for (size_t index = 0; index < 4 && cursor != NULL; ++index) {
        const char *comma = strchr(cursor, ',');
        fields[index] = cursor;
        lengths[index] = comma != NULL ? (size_t) (comma - cursor) : strlen(cursor);
        cursor = comma != NULL ? comma + 1 : NULL;
    }
    if (fields[0] != NULL && lengths[0] > 0) {
        info->vuid = span_to_int32(fields[0], lengths[0]);
    }
    if (fields[1] != NULL && lengths[1] > 0) {
        info->user_id = span_to_int32(fields[1], lengths[1]);
    }
    if (fields[2] != NULL && lengths[2] > 0) {
        box_link_copy_truncated_span(info->package_name, sizeof(info->package_name), fields[2],
                                     lengths[2]);
    }
    if (fields[3] != NULL && lengths[3] > 0) {
        box_link_copy_truncated_span(info->process_name, sizeof(info->process_name), fields[3],
                                     lengths[3]);
    }
    (*env)->ReleaseStringUTFChars(env, resolved, chars);
    (*env)->DeleteLocalRef(env, resolved);
    return true;
}

// Java 侧 LinkNative.resolveConfig(int userId, int vpid, String packageName)
// 返回 {internalPrefix, externalPrefix, hostPackage}，算不出来返回 null。
static bool java_resolve_config(const box_link_client_info_t *info,
                                box_link_remote_config_t *config) {
    java_bridge_t *java = bridge();
    if (!java->installed || java->resolve_config == NULL || info == NULL || config == NULL) {
        return false;
    }
    JNIEnv *env = attach_env(java->vm);
    if (env == NULL) {
        return false;
    }
    jstring package_name = (*env)->NewStringUTF(env, info->package_name);
    if (package_name == NULL) {
        clear_exception(env);
        return false;
    }
    jobjectArray result = (jobjectArray) (*env)->CallStaticObjectMethod(
            env, java->clazz, java->resolve_config, (jint) info->user_id, (jint) info->vpid,
            package_name);
    if ((*env)->ExceptionCheck(env)) {
        clear_exception(env);
        return false;
    }
    if (result == NULL || (*env)->GetArrayLength(env, result) < 3) {
        if (result != NULL) {
            (*env)->DeleteLocalRef(env, result);
        }
        return false;
    }
    jstring internal_prefix = (jstring) (*env)->GetObjectArrayElement(env, result, 0);
    jstring external_prefix = (jstring) (*env)->GetObjectArrayElement(env, result, 1);
    jstring host_package = (jstring) (*env)->GetObjectArrayElement(env, result, 2);
    copy_java_string(env, internal_prefix, config->internal_prefix,
                     sizeof(config->internal_prefix));
    copy_java_string(env, external_prefix, config->external_prefix,
                     sizeof(config->external_prefix));
    copy_java_string(env, host_package, config->host_package, sizeof(config->host_package));
    copy_java_string(env, package_name, config->package_name, sizeof(config->package_name));
    (*env)->DeleteLocalRef(env, package_name);
    if (internal_prefix != NULL) {
        (*env)->DeleteLocalRef(env, internal_prefix);
    }
    if (external_prefix != NULL) {
        (*env)->DeleteLocalRef(env, external_prefix);
    }
    if (host_package != NULL) {
        (*env)->DeleteLocalRef(env, host_package);
    }
    (*env)->DeleteLocalRef(env, result);
    config->user_id = info->user_id;
    config->vpid = info->vpid;
    // 前缀至少要有一个：不然这份配置对 io 重定向毫无意义，当作解析失败。
    return config->internal_prefix[0] != '\0';
}

// 身份 + 运行期配置的数组形态，Java 侧两处回调共用：
//   { vpid, parentVpid, vuid, userId, packageName, processName,
//     internalPrefix, externalPrefix, hostPackage }
//
// 一次调用同时给出身份与运行期配置 —— 这就是注册回包里"按 vpid 发放的
// clientconfig"。返回 false 表示数组格式不对或前缀缺失。
static bool parse_identity_array(JNIEnv *env, jobjectArray result, box_link_client_info_t *info,
                                 box_link_remote_config_t *config) {
    if (result == NULL || (*env)->GetArrayLength(env, result) < 9) {
        if (result != NULL) {
            (*env)->DeleteLocalRef(env, result);
        }
        return false;
    }

    jstring own_vpid = array_field(env, result, 0);
    jstring parent_vpid = array_field(env, result, 1);
    jstring vuid = array_field(env, result, 2);
    jstring user_id = array_field(env, result, 3);
    jstring package_name = array_field(env, result, 4);
    jstring process_name = array_field(env, result, 5);
    jstring internal_prefix = array_field(env, result, 6);
    jstring external_prefix = array_field(env, result, 7);
    jstring host_package = array_field(env, result, 8);

    copy_java_number(env, own_vpid, &info->vpid);
    copy_java_number(env, parent_vpid, &info->parent_vpid);
    copy_java_number(env, vuid, &info->vuid);
    copy_java_number(env, user_id, &info->user_id);
    copy_java_string(env, package_name, info->package_name, sizeof(info->package_name));
    copy_java_string(env, process_name, info->process_name, sizeof(info->process_name));
    copy_java_string(env, internal_prefix, config->internal_prefix,
                     sizeof(config->internal_prefix));
    copy_java_string(env, external_prefix, config->external_prefix,
                     sizeof(config->external_prefix));
    copy_java_string(env, host_package, config->host_package, sizeof(config->host_package));
    copy_java_string(env, package_name, config->package_name, sizeof(config->package_name));

    // C: 旧实现用 range-for 遍历 9 个 jstring 局部引用；C 里改成定长数组 + 下标。
    const jstring fields[9] = {own_vpid, parent_vpid, vuid, user_id,
                               package_name, process_name, internal_prefix, external_prefix,
                               host_package};
    for (size_t index = 0; index < 9; ++index) {
        if (fields[index] != NULL) {
            (*env)->DeleteLocalRef(env, fields[index]);
        }
    }
    (*env)->DeleteLocalRef(env, result);

    config->user_id = info->user_id;
    config->vpid = info->vpid;
    // 前缀至少要有一个，否则这份配置对 io 重定向毫无意义。
    return config->internal_prefix[0] != '\0';
}

// 按 vpid 取完整 clientconfig（虚拟应用主进程那条路）。
//
// 在 socket 读线程上被调用：必须快（一次 map 查找），不能阻塞。
static bool java_resolve_by_vpid(int32_t vpid, box_link_client_info_t *info,
                                 box_link_remote_config_t *config) {
    java_bridge_t *java = bridge();
    if (!java->installed || java->resolve_by_vpid == NULL) {
        return false;
    }
    JNIEnv *env = attach_env(java->vm);
    if (env == NULL) {
        return false;
    }
    jobjectArray result = (jobjectArray) (*env)->CallStaticObjectMethod(
            env, java->clazz, java->resolve_by_vpid, (jint) vpid);
    if ((*env)->ExceptionCheck(env)) {
        clear_exception(env);
        return false;
    }
    return parse_identity_array(env, result, info, config);
}

// 子孙进程：客户端只报了父进程的 vpid，由 Java 侧分配一个新 vpid 并登记。
// 回包形态与 java_resolve_by_vpid 完全一致（vpid 是分配结果）。
static bool java_resolve_child(int32_t parent_vpid, int32_t pid, box_link_client_info_t *info,
                               box_link_remote_config_t *config) {
    java_bridge_t *java = bridge();
    if (!java->installed || java->resolve_child == NULL) {
        return false;
    }
    JNIEnv *env = attach_env(java->vm);
    if (env == NULL) {
        return false;
    }
    jobjectArray result = (jobjectArray) (*env)->CallStaticObjectMethod(
            env, java->clazz, java->resolve_child, (jint) parent_vpid, (jint) pid);
    if ((*env)->ExceptionCheck(env)) {
        clear_exception(env);
        return false;
    }
    return parse_identity_array(env, result, info, config);
}

// link 会话断开：Java 侧据此回收子孙进程记录（那些进程没有 binder 记录，
// linkToDeath 那条路走不到它们身上）。
static void java_client_gone(int32_t pid) {
    java_bridge_t *java = bridge();
    if (!java->installed || java->client_gone == NULL) {
        return;
    }
    JNIEnv *env = attach_env(java->vm);
    if (env == NULL) {
        return;
    }
    (*env)->CallStaticVoidMethod(env, java->clazz, java->client_gone, (jint) pid);
    if ((*env)->ExceptionCheck(env)) {
        clear_exception(env);
    }
}

// ------------------------------------------------------------------
// 导出（符号名逐字符保持：Java 侧按名字绑定）
// ------------------------------------------------------------------

// 安装 Java 侧的解析器，之后 pid → 身份 / 身份 → 配置都由 Java 回答。
JNIEXPORT jboolean JNICALL
Java_xin_micro_blackbox_server_link_LinkNative_native_1installResolvers(JNIEnv *env, jclass clazz) {
    (void) clazz;
    java_bridge_t *java = bridge();
    if (java->clazz == NULL) {
        jclass local = (*env)->FindClass(env, g_link_native_class);
        if (local == NULL) {
            clear_exception(env);
            __android_log_print(ANDROID_LOG_ERROR, BOX_LINK_LOG_TAG,
                                "unable to locate %s; the resolvers stay unavailable",
                                g_link_native_class);
            return JNI_FALSE;
        }
        java->clazz = (jclass) (*env)->NewGlobalRef(env, local);
        (*env)->DeleteLocalRef(env, local);
        if (java->clazz == NULL) {
            clear_exception(env);
            return JNI_FALSE;
        }
    }

    java->resolve_client =
            (*env)->GetStaticMethodID(env, java->clazz, "resolveClient", "(I)Ljava/lang/String;");
    if (java->resolve_client == NULL) {
        // 必须清掉 NoSuchMethodError，否则它会污染后面所有 JNI 调用。
        clear_exception(env);
        __android_log_print(ANDROID_LOG_ERROR, BOX_LINK_LOG_TAG,
                            "LinkNative.resolveClient(int) is missing");
        return JNI_FALSE;
    }

    java->resolve_config = (*env)->GetStaticMethodID(
            env, java->clazz, "resolveConfig", "(IILjava/lang/String;)[Ljava/lang/String;");
    if (java->resolve_config == NULL) {
        clear_exception(env);
        __android_log_print(ANDROID_LOG_ERROR, BOX_LINK_LOG_TAG,
                            "LinkNative.resolveConfig(int, int, String) is missing");
        return JNI_FALSE;
    }

    java->resolve_by_vpid = (*env)->GetStaticMethodID(
            env, java->clazz, "resolveByVpid", "(I)[Ljava/lang/String;");
    if (java->resolve_by_vpid == NULL) {
        // vpid 解析器是可选的：缺了它仍然走 pid 三级解析的回退路径。
        clear_exception(env);
        __android_log_print(ANDROID_LOG_WARN, BOX_LINK_LOG_TAG,
                            "LinkNative.resolveByVpid(int) is missing; "
                            "falling back to pid resolution");
    } else {
        box_link_service_set_vpid_resolver(&java_resolve_by_vpid);
    }

    java->resolve_child =
            (*env)->GetStaticMethodID(env, java->clazz, "resolveChild", "(II)[Ljava/lang/String;");
    if (java->resolve_child == NULL) {
        // 子孙进程登记器是必须的：缺了它，exec / fork 出来的进程永远拿不到自己的
        // vpid 与 clientconfig。
        clear_exception(env);
        __android_log_print(ANDROID_LOG_ERROR, BOX_LINK_LOG_TAG,
                            "LinkNative.resolveChild(int, int) is missing");
        return JNI_FALSE;
    }
    box_link_service_set_child_resolver(&java_resolve_child);

    java->client_gone = (*env)->GetStaticMethodID(env, java->clazz, "onClientGone", "(I)V");
    if (java->client_gone == NULL) {
        // 回收是可选的（不做只是白占子进程池的槽位）。
        clear_exception(env);
        __android_log_print(ANDROID_LOG_WARN, BOX_LINK_LOG_TAG,
                            "LinkNative.onClientGone(int) is missing; "
                            "child records will not be reclaimed");
    } else {
        box_link_service_set_client_gone(&java_client_gone);
    }

    java->installed = true;
    box_link_service_set_resolver(&java_resolve_client, &java_resolve_config);
    return JNI_TRUE;
}

JNIEXPORT jint JNICALL
Java_xin_micro_blackbox_server_link_LinkNative_native_1clientCount(JNIEnv *env, jclass clazz) {
    (void) env;
    (void) clazz;
    return (jint) box_link_service_client_count();
}

// 每个元素是 "pid,vpid,parentVpid,vuid,userId,packageName,processName"。
JNIEXPORT jobjectArray JNICALL
Java_xin_micro_blackbox_server_link_LinkNative_native_1clientSnapshot(JNIEnv *env, jclass clazz) {
    (void) clazz;
    // C: 旧实现拿的是 std::vector<ClientInfo>（一次性拷贝）；C 的接口是「调用方
    //    提供缓冲 + 容量」，所以先问总数、再分配、再取一次。两次调用之间注册表可能
    //    变化（客户端只会在 peer_gone / shutdown 时消失，也可能有新注册），因此用
    //    第二次的返回值与容量取小，得到实际写入的条数。
    const size_t total = box_link_service_snapshot_clients(NULL, 0);
    box_link_client_info_t *clients = NULL;
    size_t count = 0;
    if (total > 0) {
        clients = (box_link_client_info_t *) calloc(total, sizeof(*clients));
        if (clients == NULL) {
            __android_log_print(ANDROID_LOG_ERROR, BOX_LINK_LOG_TAG,
                                "unable to allocate room for %zu client records", total);
            return NULL;
        }
        const size_t now = box_link_service_snapshot_clients(clients, total);
        count = now < total ? now : total;
    }

    jclass string_class = (*env)->FindClass(env, "java/lang/String");
    if (string_class == NULL) {
        clear_exception(env);
        free(clients);
        return NULL;
    }
    jobjectArray array = (*env)->NewObjectArray(env, (jsize) count, string_class, NULL);
    if (array == NULL) {
        clear_exception(env);
        (*env)->DeleteLocalRef(env, string_class);
        free(clients);
        return NULL;
    }

    for (size_t i = 0; i < count; ++i) {
        const box_link_client_info_t *info = &clients[i];
        char buffer[1024];
        snprintf(buffer, sizeof(buffer), "%d,%d,%d,%d,%d,%s,%s", info->pid, info->vpid,
                 info->parent_vpid, info->vuid, info->user_id, info->package_name,
                 info->process_name);
        jstring element = (*env)->NewStringUTF(env, buffer);
        if (element == NULL) {
            clear_exception(env);
            (*env)->DeleteLocalRef(env, string_class);
            free(clients);
            return array;
        }
        (*env)->SetObjectArrayElement(env, array, (jsize) i, element);
        (*env)->DeleteLocalRef(env, element);
    }
    // C: 旧实现里 clients 是 std::vector（函数返回时自动释放）；C 里必须显式 free。
    (*env)->DeleteLocalRef(env, string_class);
    free(clients);
    return array;
}

// 整份框架名单。Java 侧一次给全四份表（隐藏 / 自身 / shim / 自有目录），
// 传 null 的桶表示「这一桶不下发、保持当前值」，传空数组表示「显式清空」。
//
// C: 旧实现先建一个空 Config::LibrarySets 再逐桶赋值 std::vector；C 里必须
//    library_sets_init（它按线格式上限把四张定长表一次 allocate 好）再往里填，
//    函数出口 library_sets_free。
JNIEXPORT jint JNICALL
Java_xin_micro_blackbox_server_link_LinkNative_native_1setLibrarySets(
        JNIEnv *env, jclass clazz, jobjectArray hidden, jobjectArray self, jobjectArray shim,
        jobjectArray directories) {
    (void) clazz;
    box_config_library_sets_t sets;
    box_config_library_sets_init(&sets);
    if (hidden != NULL) {
        sets.has_hidden = true;
        fill_name_list(env, hidden, &sets.hidden);
    }
    if (self != NULL) {
        sets.has_self = true;
        fill_name_list(env, self, &sets.self);
    }
    if (shim != NULL) {
        sets.has_shim = true;
        fill_name_list(env, shim, &sets.shim);
    }
    if (directories != NULL) {
        sets.has_directories = true;
        fill_name_list(env, directories, &sets.directories);
    }
    const jint delivered = (jint) box_link_service_set_library_sets(&sets);
    box_config_library_sets_free(&sets);
    return delivered;
}

JNIEXPORT jint JNICALL
Java_xin_micro_blackbox_server_link_LinkNative_native_1setHiddenLibraries(JNIEnv *env, jclass clazz,
                                                                          jobjectArray libraries) {
    (void) clazz;
    // C: 旧实现把 to_string_vector 的返回值直接当实参传给 service_set_hidden_libraries；
    //    C 里定长表要先 acquire、用完 release。
    box_name_list_t list;
    memset(&list, 0, sizeof(list));
    box_name_list_acquire(&list, BOX_CONFIG_MAX_LIBRARIES, BOX_CONFIG_MAX_LIBRARY_NAME);
    fill_name_list(env, libraries, &list);
    const jint delivered = (jint) box_link_service_set_hidden_libraries(&list);
    box_name_list_release(&list);
    return delivered;
}

// 兜底配置：当 Java 解析器算不出某个进程的前缀时用它。
JNIEXPORT jint JNICALL
Java_xin_micro_blackbox_server_link_LinkNative_native_1setRemoteConfig(
        JNIEnv *env, jclass clazz, jint user_id, jint vpid, jstring package_name,
        jstring internal_prefix, jstring external_prefix, jstring host_package) {
    (void) clazz;
    box_link_remote_config_t config;
    box_link_remote_config_init(&config);
    config.user_id = user_id;
    config.vpid = vpid;
    copy_java_string(env, package_name, config.package_name, sizeof(config.package_name));
    copy_java_string(env, internal_prefix, config.internal_prefix, sizeof(config.internal_prefix));
    copy_java_string(env, external_prefix, config.external_prefix, sizeof(config.external_prefix));
    copy_java_string(env, host_package, config.host_package, sizeof(config.host_package));
    return (jint) box_link_service_set_remote_config(&config);
}

JNIEXPORT jint JNICALL
Java_xin_micro_blackbox_server_link_LinkNative_native_1quit(JNIEnv *env, jclass clazz, jint pid) {
    (void) env;
    (void) clazz;
    return (jint) box_link_service_quit(pid);
}

JNIEXPORT jbyteArray JNICALL
Java_xin_micro_blackbox_server_link_LinkNative_native_1invokeClient(JNIEnv *env, jclass clazz,
                                                                    jint pid, jint function_id,
                                                                    jbyteArray payload) {
    (void) clazz;
    box_buf_t request = BOX_BUF_INIT;
    to_byte_buffer(env, payload, &request);
    box_buf_t reply = BOX_BUF_INIT;
    if (!box_link_service_invoke_client(pid, function_id, request.data, request.size, &reply)) {
        box_buf_free(&reply);
        box_buf_free(&request);
        return NULL;
    }
    jbyteArray result = to_byte_array(env, &reply);
    box_buf_free(&reply);
    box_buf_free(&request);
    return result;
}

JNIEXPORT void JNICALL
Java_xin_micro_blackbox_server_link_LinkNative_native_1shutdown(JNIEnv *env, jclass clazz) {
    (void) env;
    (void) clazz;
    box_link_service_shutdown();
}

// 打开 socket 通道。只在宿主 :black 进程里调用（见 LinkEncapsulation.init）。
JNIEXPORT jboolean JNICALL
Java_xin_micro_blackbox_server_link_LinkNative_native_1startSocketServer(JNIEnv *env,
                                                                         jclass clazz) {
    (void) env;
    (void) clazz;
    return box_link_service_socket_start((uint32_t) getuid()) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jint JNI_OnLoad(JavaVM *vm, void *reserved) {
    (void) reserved;
    JNIEnv *env = NULL;
    if ((*vm)->GetEnv(vm, (void **) &env, JNI_VERSION_1_6) != JNI_OK) {
        return JNI_EVERSION;
    }
    bridge()->vm = vm;
    return JNI_VERSION_1_6;
}
