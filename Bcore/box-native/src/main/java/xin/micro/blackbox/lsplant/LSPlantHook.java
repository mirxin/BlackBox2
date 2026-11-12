package xin.micro.blackbox.lsplant;

import androidx.annotation.Keep;

import java.lang.reflect.Constructor;
import java.lang.reflect.Member;
import java.lang.reflect.Method;

/**
 * LSPlant 的 Java 封装层。
 *
 * <p>LSPlant 的 native {@code Hook(env, target, hooker, callback)} 接收的是
 * {@code java.lang.reflect.Executable}（Android 8.0+；更低版本是
 * {@code java.lang.reflect.AbstractMethod}），{@code Method} 和 {@code Constructor}
 * 都属于这个类型，native 侧也已经通过 {@code ArtMethod::IsConstructor()} 区分了
 * 构造方法（生成 hooker 时方法名用 "constructor"）。所以构造方法和普通方法走的是
 * 完全相同的链路，封装层之前只是没有把 {@code Constructor} 暴露出来。</p>
 *
 * <p>构造方法语义提醒：<b>{@code <init>} 在 ART 里返回 void，{@code onHooked} 的返回值
 * 会被丢弃</b>。想执行原构造方法必须显式调用
 * {@link HookHandle#invokeOriginal(Object, Object...)}；不调用就意味着原构造方法体
 * 不会执行，对象会停在字段未初始化的状态。</p>
 */
public final class LSPlantHook {
    private static final String TAG = "LSPlantHook";

    private LSPlantHook() {
    }

    /**
     * Hook 一个普通方法。
     */
    public static HookHandle hookMethod(Method method, HookCallback callback) {
        return hook(method, callback);
    }

    /**
     * Hook 一个构造方法（{@code <init>}）。
     *
     * <p>回调时机：原构造方法体执行之前（ART 已经分配好 {@code this}，但字段尚未初始化）。
     * {@code receiver} 就是正在构造的对象，{@code args} 是构造方法的参数（不含 {@code this}）。</p>
     *
     * <p>每个 {@code Constructor} 只能 hook 一次，重复 hook 会被 LSPlant 拒绝并返回 null，
     * 本方法会抛 {@link IllegalStateException}；需要先 {@link #unhookConstructor(Constructor)}。</p>
     *
     * @param constructor 目标构造方法，不能为 null
     * @param callback    回调，不能为 null
     * @return hook 句柄，可通过 {@link HookHandle#invokeOriginal(Object, Object...)} 执行原构造方法
     */
    public static HookHandle hookConstructor(Constructor<?> constructor, HookCallback callback) {
        return hook(constructor, callback);
    }

    /**
     * 与 {@link #hookConstructor(Constructor, HookCallback)} 等价的 {@code hookMethod} 重载。
     *
     * <p>保留这个重载是为了兼容「按方法名反射探测封装层能力」的插件：它们会在
     * {@code LSPlantHook} 上找第一个参数可接收 {@code Constructor} 的 {@code hookMethod}。
     * 新代码请直接调用 {@link #hookConstructor(Constructor, HookCallback)}。</p>
     */
    public static HookHandle hookMethod(Constructor<?> constructor, HookCallback callback) {
        return hook(constructor, callback);
    }

    /**
     * 普通方法和构造方法的公共 hook 实现。
     */
    private static HookHandle hook(Member target, HookCallback callback) {
        checkTarget(target);
        if (callback == null) {
            throw new NullPointerException("callback == null");
        }

        // 先创建 handle 占位，再 nativeHook，最后回填 backup
        HookHandle handle = new HookHandle(target, null);
        HookCallbackBridge bridge = new HookCallbackBridge(callback, handle);
        try {
            Method callbackMethod = HookCallbackBridge.class.getDeclaredMethod("callback", Object[].class);
            Object backup = native_hookMethod(target, bridge, callbackMethod);
            if (backup == null) {
                throw new IllegalStateException("LSPlant hook failed: " + target);
            }
            handle.setBackupMethod(backup);
            return handle;
        } catch (NoSuchMethodException e) {
            throw new IllegalStateException("Bridge callback method missing", e);
        }
    }

    public static boolean isHooked(Method method) {
        return isHooked((Member) method);
    }

    public static boolean isHooked(Constructor<?> constructor) {
        return isHooked((Member) constructor);
    }

    public static boolean unhookMethod(Method method) {
        return unhook((Member) method);
    }

    public static boolean unhookConstructor(Constructor<?> constructor) {
        return unhook((Member) constructor);
    }

    static boolean isHooked(Member target) {
        checkTarget(target);
        return native_isHooked(target);
    }

    static boolean unhook(Member target) {
        checkTarget(target);
        return native_unhookMethod(target);
    }

    private static void checkTarget(Member target) {
        if (target == null) {
            throw new NullPointerException("target == null");
        }
        if (!(target instanceof Method) && !(target instanceof Constructor)) {
            throw new IllegalArgumentException("target must be Method or Constructor: " + target);
        }
    }

    // 名字里的 Method 是历史遗留：native 入口实际接收的是 Executable（Method 或 Constructor），
    // 由 lsplant 自己校验类型，和 LSPosed 官方 test 里的 Hooker.doHook(Member, Method) 一致。
    @Keep
    private static native Object native_hookMethod(Object target, Object hooker, Method callback); // hooker = 上下文对象

    @Keep
    private static native boolean native_unhookMethod(Object target);

    @Keep
    private static native boolean native_isHooked(Object target);
}
