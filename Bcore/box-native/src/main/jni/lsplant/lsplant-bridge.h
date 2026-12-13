#ifndef BOX_LSPLANT_LSPLANT_BRIDGE_H
#define BOX_LSPLANT_LSPLANT_BRIDGE_H

#include <stdbool.h>
#include <stdint.h>

#include <jni.h>

#ifdef __cplusplus
extern "C" {
#endif

// lsplant/ 目录唯一的对外契约。本头必须能被 C 编译器直接包含（已用 NDK clang 的
// -std=gnu11 验证），因此里面只有 C 类型与 extern "C" 函数。
//
// ---------------------------------------------------------------------------
// 为什么这个目录还留着 C++（C_STYLE.md 第 2 节允许的唯一例外之一）
// ---------------------------------------------------------------------------
//
// lsplant AAR 的 lsplant.hpp 把初始化参数结构定成了 C 表达不了的类型：
//
//   struct InitInfo {
//       using InlineHookFunType = std::function<void *(void *target, void *hooker)>;
//       using InlineUnhookFunType = std::function<bool(void *func)>;
//       using ArtSymbolResolver = std::function<void *(std::string_view symbol_name)>;
//       using ArtSymbolPrefixResolver = std::function<void *(std::string_view symbol_prefix)>;
//       std::string_view generated_class_name;
//       std::string_view generated_source_name;
//   };
//   bool Init(JNIEnv *env, const InitInfo &info);
//
// 4 个 std::function + 2 个 std::string_view + 一个引用参数，C 里没有对应物：
// 函数指针能替 std::function，但替不了「带捕获的闭包」这一语义，也替不了
// std::string_view 这种「指针 + 长度」的类类型；而 InitInfo 是第三方 ABI，不能改。
// 所以 lsplant/ 保留 3 个 C++ TU 做「C 结构体 <-> C++ 类型」的转换：
//
//   lsplant-helper.cpp       解析 libart 符号 + 组装 InitInfo + lsplant::Init
//   lsplant-unhook-guard.cpp opaque JNI id 下的 UnHook 绕行层
//   lsplant-bridge.cpp       JNI 入口（lsplant::Hook / UnHook / IsHooked）+ InitLsplant
//
// 业务逻辑一概不在 .cpp 里；C 侧能看到的只有本头声明的这几个入口。C_STYLE.md 第 2 节
// 要求这三个 TU 各自编成独立 STATIC 小库，不要进 vmcore 的 target_precompile_headers
// （不能让 C 的 PCH 被 C++ TU 复用）。

// ---------------------------------------------------------------------------
// lsplant 初始化
// ---------------------------------------------------------------------------

// inline hook 后端。由 C 侧提供（vmcore 里是 Dobby 的两个包装函数），桥接层把它包成
// std::function 塞进 lsplant::InitInfo。
//
// target 是要 hook 的原函数，replacement 是替换函数；返回可直接调用回原逻辑的
// backup 地址，失败返回 NULL。
typedef void *(*box_lsplant_inline_hooker_t)(void *target, void *replacement);
typedef bool (*box_lsplant_inline_unhooker_t)(void *target);

// 从进程里已加载的 libart.so（含 .gnu_debugdata 里的 xz 符号表）解析 ART 符号，
// 组装 lsplant::InitInfo 并执行 lsplant::Init。
//
// generated_class_name / generated_source_name 不能为空（lsplant 生成的桩类名）；
// 传 NULL 时用桥接层内置的默认名。返回 false 表示初始化失败 —— 调用方按原样只记日志，
// 不影响其余功能。
bool box_lsplant_init(JNIEnv *env, box_lsplant_inline_hooker_t inline_hooker,
                      box_lsplant_inline_unhooker_t inline_unhooker,
                      const char *generated_class_name, const char *generated_source_name);

// ---------------------------------------------------------------------------
// UnHook 绕行层（opaque JNI id）
// ---------------------------------------------------------------------------
//
// lsplant UnHook 在 java-debuggable 运行时（ART 使用 opaque JNI id）会 SIGSEGV 的绕行层。
//
// 崩溃点是 lsplant v6.4 的 UnHook 里那一行裸调用：
//
//   auto *backup_method = env->FromReflectedMethod(reflected_backup);
//
// 宿主 APK 是 debuggable 包，访客进程的 ART 因此在 Runtime::Start 里把 JniIdType
// 定成了 kIndices（opaque JNI id）。于是 env->FromReflectedMethod 走
// JniIdManager::EncodeMethodId(ArtMethod*) -> EncodeGenericId()，后者用
// GetIdOffset(t->GetDeclaringClass(), ...) 算出下标后直接取数组元素（不做越界检查）。
// backup 是 DexBuilder 现造的那个类里复制出来的 ArtMethod 副本，不在任何类的方法表里，
// 算出的下标越界 —— 也就是崩溃日志里那个 fault addr 0x3764c1b68。
//
// lsplant 自己的对策是 hook EncodeGenericId 把 backup 换回 target：
//
//   if (auto *target = IsBackup(method.Get()); target) method.Set(target);
//
// 但 v6.4 的 UnHook 先把 backup 从 hooked_methods_ 里删掉、之后才做这次编码，
// IsBackup() 必然落空。上游 06bd341（6.4 之后，没有任何发行版包含）就是把这两行
// 的顺序调过来。
//
// 这里不动 lsplant 内部（也没有可升级的发行版），而是在外面造出同样的结果。
// ART 的 ArtMethod::FromReflectedMethod 就是读 mirror::Executable 的 art_method_
// 成员，即 Java 层 Executable#artMethod 这个 long 字段；所以在 UnHook 之前把这个
// 字段临时指向 target 的 ArtMethod，ART 编码出来的就是 target 的 id —— 与上游修复后
// 逐比特一致（上游修复后同样是把 backup 换回 target 再编码）。
//
// 好处：不解析任何 libart 符号、不往 ART 里装 inline hook、无额外运行期开销。
// 只在确实使用 opaque JNI id 时动手：指针模式下 lsplant 本来就不会崩，也不该改行为。

// UnHook 的前后状态。
//
// target_art_method 是目标方法的 ArtMethod 指针（也是登记表的 key）；
// saved_art_method 是 backup 对象上 artMethod 字段的原值（仅在 applied 时有效）；
// backup 是 backup Method 对象的局部引用（before_unhook 里 pin 住，after_unhook 负责释放）。
//
// C: 旧实现是 box::LsplantUnhookGuard::Redirect（C++ 结构体，接口上按 const 引用传递）。
//    C 没有引用，改成同名纯 C 结构体 + 按值返回、按 const 指针传入。
typedef struct box_lsplant_unhook_redirect {
    void *target_art_method;
    void *saved_art_method;
    jobject backup;
    bool applied;
} box_lsplant_unhook_redirect_t;

// 一次 Hook 成功之后登记 target -> backup（内部持有 backup 的全局引用）。
// 指针模式（非 opaque id）下直接返回，不登记任何东西。
void box_lsplant_unhook_guard_record(JNIEnv *env, jobject target, jobject backup);

// UnHook 之前调用。返回值的 applied == true 表示确实改过 backup 的 artMethod 字段，
// 必须把整个返回值原样交给 box_lsplant_unhook_guard_after_unhook。
box_lsplant_unhook_redirect_t box_lsplant_unhook_guard_before_unhook(JNIEnv *env, jobject target);

// UnHook 之后调用：还原 backup 的 artMethod，并在 unhooked 时注销登记。
// unhooked == false（UnHook 返回 false，目标其实还挂着）时只还原字段、保留登记，
// 否则后面的重试就没有可用的映射了。
void box_lsplant_unhook_guard_after_unhook(JNIEnv *env,
                                            const box_lsplant_unhook_redirect_t *redirect,
                                            bool unhooked);

// ---------------------------------------------------------------------------
// JNI 入口
// ---------------------------------------------------------------------------

// JNI_OnLoad 里调用的装配入口：把 Dobby 的 hook/unhook 包装与生成的桩类名交给
// box_lsplant_init。实现在 lsplant-bridge.cpp（原 lsplant-loader.cpp 合并进来）。
bool InitLsplant(JNIEnv *env);

// 以下三个导出符号由 lsplant-bridge.cpp 定义，逐字符不变（Java 侧按名字绑定到
// xin.micro.blackbox.lsplant.LSPlantHook）。这里列出便于检索，不在头里重复声明：
//
//   Java_xin_micro_blackbox_lsplant_LSPlantHook_native_1hookMethod
//   Java_xin_micro_blackbox_lsplant_LSPlantHook_native_1unhookMethod
//   Java_xin_micro_blackbox_lsplant_LSPlantHook_native_1isHooked
//
// 它们只能待在 .cpp 里：lsplant::Hook / UnHook / IsHooked 的接收类型是
// java.lang.reflect.Executable，返回值是 ART 内部构造的 Method 对象，没有 C 等价物。

#ifdef __cplusplus
}
#endif

#endif  // BOX_LSPLANT_LSPLANT_BRIDGE_H
