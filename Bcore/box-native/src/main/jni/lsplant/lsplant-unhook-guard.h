#pragma once

#include <jni.h>

namespace box {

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
class LsplantUnhookGuard {
public:
    // UnHook 的前后状态。
    //
    // target_art_method 是目标方法的 ArtMethod 指针（也是登记表的 key）；
    // saved_art_method 是 backup 对象上 artMethod 字段的原值（仅在 applied 时有效）；
    // backup 是 backup Method 对象的局部引用（BeforeUnhook 里 pin 住，AfterUnhook 负责释放）。
    struct Redirect {
        void *target_art_method;
        void *saved_art_method;
        jobject backup;
        bool applied;
    };

    // 一次 Hook 成功之后登记 target -> backup（内部持有 backup 的全局引用）。
    // 指针模式（非 opaque id）下直接返回，不登记任何东西。
    static void Record(JNIEnv *env, jobject target, jobject backup);

    // UnHook 之前调用。applied == true 表示确实改过 backup 的 artMethod 字段，
    // 必须原样把返回值交给 AfterUnhook。
    static Redirect BeforeUnhook(JNIEnv *env, jobject target);

    // UnHook 之后调用：还原 backup 的 artMethod，并在 unhooked 时注销登记。
    // unhooked == false（UnHook 返回 false，目标其实还挂着）时只还原字段、保留登记，
    // 否则后面的重试就没有可用的映射了。
    static void AfterUnhook(JNIEnv *env, const Redirect &redirect, bool unhooked);
};

}  // namespace box
