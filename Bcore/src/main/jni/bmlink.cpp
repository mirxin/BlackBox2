#include <android/log.h>
#include <jni.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

// 两端共用的协议 / 函数表仍在 Bcore/box-native/src/main/jni/link/，按裸名引用
#include "config/config.h"
#include "link/link.h"
// service 侧实现在本模块的 link/ 子目录
#include "link/link_service.h"

// 宿主 :black 进程的 link JNI 入口（libbmlink.so）。
//
// 这一层只做「Java 字符串 ↔ 定长结构」的搬运，策略都在 link/link_service.cpp 里：
//   * 监听 AF_UNIX 抽象命名空间，任何被 LD_PRELOAD 的进程都能注册（不论有没有 ART）；
//   * pid → 虚拟应用身份由 Java 侧解析（BProcessManager.findProcessByPid），
//     native 通过下面两个回调反查；
//   * 下发 / 自杀 / 反向调用都是 native 直接完成，不经过 Java。
//
// 所有方法在 socket 起不来时安全降级：返回空 / 0 / false，不抛异常。

#define LINK_LOG_TAG "LinkJNI"

namespace
{

using box::Config;
using box::Link;
using box::LinkService;

    constexpr const char *kLinkNativeClass = "xin/micro/blackbox/server/link/LinkNative";

    struct JavaBridge
    {
        JavaVM *vm = nullptr;
        jclass clazz = nullptr;      // global ref
        jmethodID resolve_client = nullptr;
        jmethodID resolve_config = nullptr;
        jmethodID resolve_by_vpid = nullptr;
        jmethodID resolve_child = nullptr;
        jmethodID client_gone = nullptr;
        bool installed = false;
    };

    // heap-new 且不析构：宿主进程只活一份，进程退出由内核回收。
    JavaBridge &bridge()
    {
        static JavaBridge *instance = new JavaBridge();
        return *instance;
    }

    JNIEnv *attach_env(JavaVM *vm)
    {
        if (vm == nullptr)
        {
            return nullptr;
        }
        JNIEnv *env = nullptr;
        const jint status = vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6);
        if (status == JNI_OK)
        {
            return env;
        }
        if (status != JNI_EDETACHED)
        {
            return nullptr;
        }
        if (vm->AttachCurrentThread(&env, nullptr) != JNI_OK)
        {
            return nullptr;
        }
        return env;
    }

    void copy_java_string(JNIEnv *env, jstring value, char *out, size_t capacity)
    {
        out[0] = '\0';
        if (value == nullptr || capacity == 0)
        {
            return;
        }
        const char *chars = env->GetStringUTFChars(value, nullptr);
        if (chars == nullptr)
        {
            return;
        }
        Link::copy_truncated(out, capacity, chars);
        env->ReleaseStringUTFChars(value, chars);
    }

    jstring array_field(JNIEnv *env, jobjectArray array, jsize index)
    {
        return static_cast<jstring>(env->GetObjectArrayElement(array, index));
    }

    void copy_java_number(JNIEnv *env, jstring value, int32_t *out)
    {
        if (value == nullptr || out == nullptr)
        {
            return;
        }
        const char *chars = env->GetStringUTFChars(value, nullptr);
        if (chars == nullptr)
        {
            return;
        }
        *out = static_cast<int32_t>(atoi(chars));
        env->ReleaseStringUTFChars(value, chars);
    }

    std::vector<std::string> to_string_vector(JNIEnv *env, jobjectArray array)
    {
        std::vector<std::string> result;
        if (array == nullptr)
        {
            return result;
        }
        const jsize count = env->GetArrayLength(array);
        result.reserve(static_cast<size_t>(count));
        for (jsize i = 0; i < count; ++i)
        {
            jstring element = static_cast<jstring>(env->GetObjectArrayElement(array, i));
            if (element == nullptr)
            {
                result.emplace_back();
                continue;
            }
            const char *chars = env->GetStringUTFChars(element, nullptr);
            if (chars != nullptr)
            {
                result.emplace_back(chars);
                env->ReleaseStringUTFChars(element, chars);
            }
            env->DeleteLocalRef(element);
        }
        return result;
    }

    jbyteArray to_byte_array(JNIEnv *env, const std::vector<uint8_t> &data)
    {
        jbyteArray result = env->NewByteArray(static_cast<jsize>(data.size()));
        if (result != nullptr && !data.empty())
        {
            env->SetByteArrayRegion(result, 0, static_cast<jsize>(data.size()),
                                    reinterpret_cast<const jbyte *>(data.data()));
        }
        return result;
    }

    std::vector<uint8_t> to_byte_vector(JNIEnv *env, jbyteArray array)
    {
        std::vector<uint8_t> data;
        if (array == nullptr)
        {
            return data;
        }
        const jsize size = env->GetArrayLength(array);
        if (size > 0)
        {
            data.resize(static_cast<size_t>(size));
            env->GetByteArrayRegion(array, 0, size, reinterpret_cast<jbyte *>(data.data()));
        }
        return data;
    }

    void clear_exception(JNIEnv *env)
    {
        if (env->ExceptionCheck())
        {
            env->ExceptionDescribe();
            env->ExceptionClear();
        }
    }

    // Java 侧 LinkNative.resolveClient(int pid) 返回
    // "vuid,userId,packageName,processName"，不属于虚拟应用时返回 null。
    //
    // 在 socket 读线程上被调用：必须快（一次 map 查找），不能阻塞。
    bool java_resolve_client(int32_t pid, Link::ClientInfo *info)
    {
        JavaBridge &java = bridge();
        if (!java.installed || java.resolve_client == nullptr)
        {
            return false;
        }
        JNIEnv *env = attach_env(java.vm);
        if (env == nullptr)
        {
            return false;
        }
        jstring resolved = static_cast<jstring>(env->CallStaticObjectMethod(
                java.clazz, java.resolve_client, static_cast<jint>(pid)));
        if (env->ExceptionCheck())
        {
            clear_exception(env);
            return false;
        }
        if (resolved == nullptr)
        {
            return false;
        }
        const char *chars = env->GetStringUTFChars(resolved, nullptr);
        if (chars == nullptr)
        {
            env->DeleteLocalRef(resolved);
            return false;
        }
        // 手工按逗号切 4 段：包名与进程名不会带逗号，够用且不用再开 Java 数组。
        const char *fields[4] = {nullptr, nullptr, nullptr, nullptr};
        size_t lengths[4] = {0, 0, 0, 0};
        const char *cursor = chars;
        for (size_t index = 0; index < 4 && cursor != nullptr; ++index)
        {
            const char *comma = strchr(cursor, ',');
            fields[index] = cursor;
            lengths[index] = comma != nullptr ? static_cast<size_t>(comma - cursor)
                                              : strlen(cursor);
            cursor = comma != nullptr ? comma + 1 : nullptr;
        }
        if (fields[0] != nullptr && lengths[0] > 0)
        {
            info->vuid = atoi(std::string(fields[0], lengths[0]).c_str());
        }
        if (fields[1] != nullptr && lengths[1] > 0)
        {
            info->userId = atoi(std::string(fields[1], lengths[1]).c_str());
        }
        if (fields[2] != nullptr && lengths[2] > 0)
        {
            Link::copy_truncated_span(info->packageName, sizeof(info->packageName),
                                           fields[2], lengths[2]);
        }
        if (fields[3] != nullptr && lengths[3] > 0)
        {
            Link::copy_truncated_span(info->processName, sizeof(info->processName),
                                           fields[3], lengths[3]);
        }
        env->ReleaseStringUTFChars(resolved, chars);
        env->DeleteLocalRef(resolved);
        return true;
    }

    // Java 侧 LinkNative.resolveConfig(int userId, int vpid, String packageName)
    // 返回 {internalPrefix, externalPrefix, hostPackage}，算不出来返回 null。
    bool java_resolve_config(const Link::ClientInfo &info, Link::RemoteConfig *config)
    {
        JavaBridge &java = bridge();
        if (!java.installed || java.resolve_config == nullptr)
        {
            return false;
        }
        JNIEnv *env = attach_env(java.vm);
        if (env == nullptr)
        {
            return false;
        }
        jstring package_name = env->NewStringUTF(info.packageName);
        if (package_name == nullptr)
        {
            clear_exception(env);
            return false;
        }
        jobjectArray result = static_cast<jobjectArray>(env->CallStaticObjectMethod(
                java.clazz, java.resolve_config, static_cast<jint>(info.userId),
                static_cast<jint>(info.vpid), package_name));
        if (env->ExceptionCheck())
        {
            clear_exception(env);
            return false;
        }
        if (result == nullptr || env->GetArrayLength(result) < 3)
        {
            if (result != nullptr)
            {
                env->DeleteLocalRef(result);
            }
            return false;
        }
        jstring internal_prefix =
                static_cast<jstring>(env->GetObjectArrayElement(result, 0));
        jstring external_prefix =
                static_cast<jstring>(env->GetObjectArrayElement(result, 1));
        jstring host_package = static_cast<jstring>(env->GetObjectArrayElement(result, 2));
        copy_java_string(env, internal_prefix, config->internalPrefix,
                         sizeof(config->internalPrefix));
        copy_java_string(env, external_prefix, config->externalPrefix,
                         sizeof(config->externalPrefix));
        copy_java_string(env, host_package, config->hostPackage, sizeof(config->hostPackage));
        copy_java_string(env, package_name, config->packageName, sizeof(config->packageName));
        env->DeleteLocalRef(package_name);
        if (internal_prefix != nullptr)
        {
            env->DeleteLocalRef(internal_prefix);
        }
        if (external_prefix != nullptr)
        {
            env->DeleteLocalRef(external_prefix);
        }
        if (host_package != nullptr)
        {
            env->DeleteLocalRef(host_package);
        }
        env->DeleteLocalRef(result);
        config->userId = info.userId;
        config->vpid = info.vpid;
        // 前缀至少要有一个：不然这份配置对 io 重定向毫无意义，当作解析失败。
        return config->internalPrefix[0] != '\0';
    }

    // 身份 + 运行期配置的数组形态，Java 侧两处回调共用：
    //   { vpid, parentVpid, vuid, userId, packageName, processName,
    //     internalPrefix, externalPrefix, hostPackage }
    //
    // 一次调用同时给出身份与运行期配置 —— 这就是注册回包里"按 vpid 发放的
    // clientconfig"。返回 false 表示数组格式不对或前缀缺失。
    bool parse_identity_array(JNIEnv *env, jobjectArray result, Link::ClientInfo *info,
                              Link::RemoteConfig *config)
    {
        if (result == nullptr || env->GetArrayLength(result) < 9)
        {
            if (result != nullptr)
            {
                env->DeleteLocalRef(result);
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
        copy_java_number(env, parent_vpid, &info->parentVpid);
        copy_java_number(env, vuid, &info->vuid);
        copy_java_number(env, user_id, &info->userId);
        copy_java_string(env, package_name, info->packageName, sizeof(info->packageName));
        copy_java_string(env, process_name, info->processName, sizeof(info->processName));
        copy_java_string(env, internal_prefix, config->internalPrefix,
                         sizeof(config->internalPrefix));
        copy_java_string(env, external_prefix, config->externalPrefix,
                         sizeof(config->externalPrefix));
        copy_java_string(env, host_package, config->hostPackage, sizeof(config->hostPackage));
        copy_java_string(env, package_name, config->packageName, sizeof(config->packageName));

        const jstring fields[] = {own_vpid,    parent_vpid,     vuid,            user_id,
                                  package_name, process_name,   internal_prefix, external_prefix,
                                  host_package};
        for (jstring value : fields)
        {
            if (value != nullptr)
            {
                env->DeleteLocalRef(value);
            }
        }
        env->DeleteLocalRef(result);

        config->userId = info->userId;
        config->vpid = info->vpid;
        // 前缀至少要有一个，否则这份配置对 io 重定向毫无意义。
        return config->internalPrefix[0] != '\0';
    }

    // 按 vpid 取完整 clientconfig（虚拟应用主进程那条路）。
    //
    // 在 socket 读线程上被调用：必须快（一次 map 查找），不能阻塞。
    bool java_resolve_by_vpid(int32_t vpid, Link::ClientInfo *info,
                              Link::RemoteConfig *config)
    {
        JavaBridge &java = bridge();
        if (!java.installed || java.resolve_by_vpid == nullptr)
        {
            return false;
        }
        JNIEnv *env = attach_env(java.vm);
        if (env == nullptr)
        {
            return false;
        }
        jobjectArray result = static_cast<jobjectArray>(
                env->CallStaticObjectMethod(java.clazz, java.resolve_by_vpid,
                                            static_cast<jint>(vpid)));
        if (env->ExceptionCheck())
        {
            clear_exception(env);
            return false;
        }
        return parse_identity_array(env, result, info, config);
    }

    // 子孙进程：客户端只报了父进程的 vpid，由 Java 侧分配一个新 vpid 并登记。
    // 回包形态与 java_resolve_by_vpid 完全一致（vpid 是分配结果）。
    bool java_resolve_child(int32_t parent_vpid, int32_t pid, Link::ClientInfo *info,
                            Link::RemoteConfig *config)
    {
        JavaBridge &java = bridge();
        if (!java.installed || java.resolve_child == nullptr)
        {
            return false;
        }
        JNIEnv *env = attach_env(java.vm);
        if (env == nullptr)
        {
            return false;
        }
        jobjectArray result = static_cast<jobjectArray>(env->CallStaticObjectMethod(
                java.clazz, java.resolve_child, static_cast<jint>(parent_vpid),
                static_cast<jint>(pid)));
        if (env->ExceptionCheck())
        {
            clear_exception(env);
            return false;
        }
        return parse_identity_array(env, result, info, config);
    }

    // link 会话断开：Java 侧据此回收子孙进程记录（那些进程没有 binder 记录，
    // linkToDeath 那条路走不到它们身上）。
    void java_client_gone(int32_t pid)
    {
        JavaBridge &java = bridge();
        if (!java.installed || java.client_gone == nullptr)
        {
            return;
        }
        JNIEnv *env = attach_env(java.vm);
        if (env == nullptr)
        {
            return;
        }
        env->CallStaticVoidMethod(java.clazz, java.client_gone, static_cast<jint>(pid));
        if (env->ExceptionCheck())
        {
            clear_exception(env);
        }
    }

}  // namespace

extern "C"
{

// 安装 Java 侧的解析器，之后 pid → 身份 / 身份 → 配置都由 Java 回答。
JNIEXPORT jboolean JNICALL
Java_xin_micro_blackbox_server_link_LinkNative_native_1installResolvers(JNIEnv *env, jclass clazz)
{
    (void) clazz;
    JavaBridge &java = bridge();
    if (java.clazz == nullptr)
    {
        jclass local = env->FindClass(kLinkNativeClass);
        if (local == nullptr)
        {
            clear_exception(env);
            __android_log_print(ANDROID_LOG_ERROR, LINK_LOG_TAG,
                                "unable to locate %s; the resolvers stay unavailable",
                                kLinkNativeClass);
            return JNI_FALSE;
        }
        java.clazz = static_cast<jclass>(env->NewGlobalRef(local));
        env->DeleteLocalRef(local);
        if (java.clazz == nullptr)
        {
            clear_exception(env);
            return JNI_FALSE;
        }
    }

    java.resolve_client = env->GetStaticMethodID(
            java.clazz, "resolveClient", "(I)Ljava/lang/String;");
    if (java.resolve_client == nullptr)
    {
        // 必须清掉 NoSuchMethodError，否则它会污染后面所有 JNI 调用。
        clear_exception(env);
        __android_log_print(ANDROID_LOG_ERROR, LINK_LOG_TAG,
                            "LinkNative.resolveClient(int) is missing");
        return JNI_FALSE;
    }

    java.resolve_config = env->GetStaticMethodID(
            java.clazz, "resolveConfig", "(IILjava/lang/String;)[Ljava/lang/String;");
    if (java.resolve_config == nullptr)
    {
        clear_exception(env);
        __android_log_print(ANDROID_LOG_ERROR, LINK_LOG_TAG,
                            "LinkNative.resolveConfig(int, int, String) is missing");
        return JNI_FALSE;
    }

    java.resolve_by_vpid = env->GetStaticMethodID(
            java.clazz, "resolveByVpid", "(I)[Ljava/lang/String;");
    if (java.resolve_by_vpid == nullptr)
    {
        // vpid 解析器是可选的：缺了它仍然走 pid 三级解析的回退路径。
        clear_exception(env);
        __android_log_print(ANDROID_LOG_WARN, LINK_LOG_TAG,
                            "LinkNative.resolveByVpid(int) is missing; "
                            "falling back to pid resolution");
    }
    else
    {
        box::LinkService::service_set_vpid_resolver(&java_resolve_by_vpid);
    }

    java.resolve_child = env->GetStaticMethodID(
            java.clazz, "resolveChild", "(II)[Ljava/lang/String;");
    if (java.resolve_child == nullptr)
    {
        // 子孙进程登记器是必须的：缺了它，exec / fork 出来的进程永远拿不到自己的
        // vpid 与 clientconfig。
        clear_exception(env);
        __android_log_print(ANDROID_LOG_ERROR, LINK_LOG_TAG,
                            "LinkNative.resolveChild(int, int) is missing");
        return JNI_FALSE;
    }
    box::LinkService::service_set_child_resolver(&java_resolve_child);

    java.client_gone = env->GetStaticMethodID(java.clazz, "onClientGone", "(I)V");
    if (java.client_gone == nullptr)
    {
        // 回收是可选的（不做只是白占子进程池的槽位）。
        clear_exception(env);
        __android_log_print(ANDROID_LOG_WARN, LINK_LOG_TAG,
                            "LinkNative.onClientGone(int) is missing; "
                            "child records will not be reclaimed");
    }
    else
    {
        box::LinkService::service_set_client_gone(&java_client_gone);
    }

    java.installed = true;
    box::LinkService::service_set_resolver(&java_resolve_client, &java_resolve_config);
    return JNI_TRUE;
}

JNIEXPORT jint JNICALL
Java_xin_micro_blackbox_server_link_LinkNative_native_1clientCount(JNIEnv *env, jclass clazz)
{
    (void) env;
    (void) clazz;
    return static_cast<jint>(box::LinkService::service_client_count());
}

// 每个元素是 "pid,vpid,parentVpid,vuid,userId,packageName,processName"。
JNIEXPORT jobjectArray JNICALL
Java_xin_micro_blackbox_server_link_LinkNative_native_1clientSnapshot(JNIEnv *env, jclass clazz)
{
    (void) clazz;
    const std::vector<box::Link::ClientInfo> clients = box::LinkService::service_clients();
    jclass string_class = env->FindClass("java/lang/String");
    if (string_class == nullptr)
    {
        clear_exception(env);
        return nullptr;
    }
    jobjectArray array =
            env->NewObjectArray(static_cast<jsize>(clients.size()), string_class, nullptr);
    if (array == nullptr)
    {
        clear_exception(env);
        return nullptr;
    }

    for (size_t i = 0; i < clients.size(); ++i)
    {
        const box::Link::ClientInfo &info = clients[i];
        char buffer[1024];
        snprintf(buffer, sizeof(buffer), "%d,%d,%d,%d,%d,%s,%s", info.pid, info.vpid,
                 info.parentVpid, info.vuid, info.userId, info.packageName, info.processName);
        jstring element = env->NewStringUTF(buffer);
        if (element == nullptr)
        {
            clear_exception(env);
            return array;
        }
        env->SetObjectArrayElement(array, static_cast<jsize>(i), element);
        env->DeleteLocalRef(element);
    }
    return array;
}

// 整份框架名单。Java 侧一次给全四份表（隐藏 / 自身 / shim / 自有目录），
// 传 null 的桶表示「这一桶不下发、保持当前值」，传空数组表示「显式清空」。
JNIEXPORT jint JNICALL
Java_xin_micro_blackbox_server_link_LinkNative_native_1setLibrarySets(JNIEnv *env, jclass clazz,
                                                          jobjectArray hidden, jobjectArray self,
                                                          jobjectArray shim,
                                                          jobjectArray directories)
{
    (void) clazz;
    box::Config::LibrarySets sets;
    if (hidden != nullptr)
    {
        sets.has_hidden = true;
        sets.hidden = to_string_vector(env, hidden);
    }
    if (self != nullptr)
    {
        sets.has_self = true;
        sets.self = to_string_vector(env, self);
    }
    if (shim != nullptr)
    {
        sets.has_shim = true;
        sets.shim = to_string_vector(env, shim);
    }
    if (directories != nullptr)
    {
        sets.has_directories = true;
        sets.directories = to_string_vector(env, directories);
    }
    return static_cast<jint>(box::LinkService::service_set_library_sets(sets));
}

JNIEXPORT jint JNICALL
Java_xin_micro_blackbox_server_link_LinkNative_native_1setHiddenLibraries(JNIEnv *env, jclass clazz,
                                                             jobjectArray libraries)
{
    (void) clazz;
    return static_cast<jint>(
            box::LinkService::service_set_hidden_libraries(to_string_vector(env, libraries)));
}

// 兜底配置：当 Java 解析器算不出某个进程的前缀时用它。
JNIEXPORT jint JNICALL
Java_xin_micro_blackbox_server_link_LinkNative_native_1setRemoteConfig(JNIEnv *env, jclass clazz, jint userId,
                                                          jint vpid, jstring packageName,
                                                          jstring internalPrefix,
                                                          jstring externalPrefix,
                                                          jstring hostPackage)
{
    (void) clazz;
    box::Link::RemoteConfig config{};
    config.userId = userId;
    config.vpid = vpid;
    copy_java_string(env, packageName, config.packageName, sizeof(config.packageName));
    copy_java_string(env, internalPrefix, config.internalPrefix, sizeof(config.internalPrefix));
    copy_java_string(env, externalPrefix, config.externalPrefix, sizeof(config.externalPrefix));
    copy_java_string(env, hostPackage, config.hostPackage, sizeof(config.hostPackage));
    return static_cast<jint>(box::LinkService::service_set_remote_config(config));
}

JNIEXPORT jint JNICALL
Java_xin_micro_blackbox_server_link_LinkNative_native_1quit(JNIEnv *env, jclass clazz, jint pid)
{
    (void) env;
    (void) clazz;
    return static_cast<jint>(box::LinkService::service_quit(pid));
}

JNIEXPORT jbyteArray JNICALL
Java_xin_micro_blackbox_server_link_LinkNative_native_1invokeClient(JNIEnv *env, jclass clazz, jint pid,
                                                       jint functionId, jbyteArray payload)
{
    (void) clazz;
    const std::vector<uint8_t> request = to_byte_vector(env, payload);
    std::vector<uint8_t> reply;
    if (!box::LinkService::service_invoke_client(pid, functionId, request.data(), request.size(), &reply))
    {
        return nullptr;
    }
    return to_byte_array(env, reply);
}

JNIEXPORT void JNICALL
Java_xin_micro_blackbox_server_link_LinkNative_native_1shutdown(JNIEnv *env, jclass clazz)
{
    (void) env;
    (void) clazz;
    box::LinkService::service_shutdown();
}

// 打开 socket 通道。只在宿主 :black 进程里调用（见 LinkEncapsulation.init）。
JNIEXPORT jboolean JNICALL
Java_xin_micro_blackbox_server_link_LinkNative_native_1startSocketServer(JNIEnv *env, jclass clazz)
{
    (void) env;
    (void) clazz;
    return box::LinkService::service_socket_start(static_cast<uint32_t>(getuid())) ? JNI_TRUE
                                                                           : JNI_FALSE;
}

JNIEXPORT jint JNI_OnLoad(JavaVM *vm, void *reserved)
{
    (void) reserved;
    JNIEnv *env = nullptr;
    if (vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6) != JNI_OK)
    {
        return JNI_EVERSION;
    }
    bridge().vm = vm;
    return JNI_VERSION_1_6;
}

} // extern "C"
