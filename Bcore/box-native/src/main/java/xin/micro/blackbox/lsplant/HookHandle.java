package xin.micro.blackbox.lsplant;

import java.lang.reflect.Constructor;
import java.lang.reflect.Member;
import java.lang.reflect.Method;
import java.lang.reflect.Modifier;

/**
 * 一次 hook 的句柄。
 *
 * <p>{@link #getMember()} 可能返回 {@link Method}，也可能返回 {@link Constructor}：
 * LSPlant 对两者走同一条 native 链路，所以句柄统一用 {@link Member} 持有目标。</p>
 */
public final class HookHandle {
    private final Member target;
    private final boolean staticMethod;
    private final boolean constructor;
    private Method backupMethod;

    HookHandle(Member target, Object backupMethod) {
        if (target == null) {
            throw new NullPointerException("target == null");
        }
        if (!(target instanceof Method) && !(target instanceof Constructor)) {
            throw new IllegalArgumentException("target must be Method or Constructor: " + target);
        }
        this.target = target;
        this.backupMethod = backupMethod instanceof Method ? (Method) backupMethod : null;
        this.staticMethod = (target.getModifiers() & Modifier.STATIC) != 0;
        this.constructor = target instanceof Constructor;
    }

    void setBackupMethod(Object backupMethod) {
        this.backupMethod = backupMethod instanceof Method ? (Method) backupMethod : null;
    }

    /**
     * @return 被 hook 的目标（{@link Method} 或 {@link Constructor}）
     */
    public Member getMember() {
        return target;
    }

    /**
     * 被 hook 的目标（{@link Method} 或 {@link Constructor}）。
     */
    public Member getTarget() {
        return target;
    }

    /**
     * 兼容旧调用方：目标为构造方法时返回 null。
     */
    public Method getTargetMethod() {
        return target instanceof Method ? (Method) target : null;
    }

    /**
     * 目标为普通方法时返回 null。
     */
    public Constructor<?> getTargetConstructor() {
        return target instanceof Constructor ? (Constructor<?>) target : null;
    }

    /**
     * 兼容按方法名反射探测的调用方（探测 {@code getMethod()} 的那一类）；
     * 目标为构造方法时返回 null。
     */
    public Method getMethod() {
        return getTargetMethod();
    }

    public Method getBackupMethod() {
        return backupMethod;
    }

    public boolean isStaticMethod() {
        return staticMethod;
    }

    public boolean isConstructor() {
        return constructor;
    }

    public boolean isHooked() {
        return LSPlantHook.isHooked(target);
    }

    public boolean unhook() {
        return LSPlantHook.unhook(target);
    }

    /**
     * 执行原方法 / 原构造方法。
     *
     * <p>构造方法：{@code receiver} 传 {@code args[0]}（正在构造的对象），
     * {@code args} 传构造方法参数；返回值为 null（{@code <init>} 在 ART 里返回 void）。</p>
     */
    public Object invokeOriginal(Object receiver, Object... args) throws Throwable {
        if (backupMethod == null) {
            throw new IllegalStateException("No backup method available for: " + target);
        }
        if (staticMethod) {
            return backupMethod.invoke(null, args);
        }
        return backupMethod.invoke(receiver, args);
    }
}
