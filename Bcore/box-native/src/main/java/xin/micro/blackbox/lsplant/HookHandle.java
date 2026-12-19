package xin.micro.blackbox.lsplant;

import java.lang.reflect.Constructor;
import java.lang.reflect.Member;
import java.lang.reflect.Method;
import java.lang.reflect.Modifier;

public final class HookHandle {
    private static final Object[] EMPTY_ARGS = new Object[0];

    private final Object stateLock = new Object();
    private final Member target;
    private final boolean staticMethod;
    private final boolean constructor;
    private volatile Method backupMethod;
    private volatile boolean resolved;

    HookHandle(Member target, Object backupMethod) {
        if (target == null) {
            throw new NullPointerException("target == null");
        }
        if (!(target instanceof Method) && !(target instanceof Constructor)) {
            throw new IllegalArgumentException("target must be Method or Constructor: " + target);
        }
        this.target = target;
        this.backupMethod = backupMethod instanceof Method ? (Method) backupMethod : null;
        this.resolved = this.backupMethod != null;
        this.staticMethod = (target.getModifiers() & Modifier.STATIC) != 0;
        this.constructor = target instanceof Constructor;
    }

    void setBackupMethod(Object backupMethod) {
        synchronized (stateLock) {
            this.backupMethod = backupMethod instanceof Method ? (Method) backupMethod : null;
            this.resolved = true;
            stateLock.notifyAll();
        }
    }

    public Member getMember() {
        return target;
    }

    public Member getTarget() {
        return target;
    }

    public Method getTargetMethod() {
        return target instanceof Method ? (Method) target : null;
    }

    public Constructor<?> getTargetConstructor() {
        return target instanceof Constructor ? (Constructor<?>) target : null;
    }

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

    public Object invokeOriginal(Object receiver, Object... args) throws Throwable {
        Method method = backupMethod;
        if (method == null) {
            synchronized (stateLock) {
                while (!resolved) {
                    try {
                        stateLock.wait();
                    } catch (InterruptedException interrupted) {
                        Thread.currentThread().interrupt();
                        throw new IllegalStateException(
                                "Interrupted waiting for hook backup: " + target, interrupted);
                    }
                }
                method = backupMethod;
            }
        }
        if (method == null) {
            throw new IllegalStateException("No backup method available for: " + target);
        }
        Object[] invokeArgs = args != null ? args : EMPTY_ARGS;
        if (staticMethod) {
            return method.invoke(null, invokeArgs);
        }
        return method.invoke(receiver, invokeArgs);
    }
}
