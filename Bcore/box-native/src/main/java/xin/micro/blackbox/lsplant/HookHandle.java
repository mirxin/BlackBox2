package xin.micro.blackbox.lsplant;

import java.lang.reflect.Method;
import java.lang.reflect.Modifier;

public final class HookHandle {
    private final Method targetMethod;
    private Method backupMethod;
    private final boolean staticMethod;

    HookHandle(Method targetMethod, Object backupMethod) {
        this.targetMethod = targetMethod;
        this.backupMethod = backupMethod instanceof Method ? (Method) backupMethod : null;
        this.staticMethod = (targetMethod.getModifiers() & Modifier.STATIC) != 0;
    }

    void setBackupMethod(Object backupMethod) {
        this.backupMethod = backupMethod instanceof Method ? (Method) backupMethod : null;
    }

    public Method getTargetMethod() {
        return targetMethod;
    }

    public Method getBackupMethod() {
        return backupMethod;
    }

    public boolean isStaticMethod() {
        return staticMethod;
    }

    public boolean isHooked() {
        return LSPlantHook.isHooked(targetMethod);
    }

    public boolean unhook() {
        return LSPlantHook.unhookMethod(targetMethod);
    }

    public Object invokeOriginal(Object receiver, Object... args) throws Throwable {
        if (backupMethod == null) {
            throw new IllegalStateException("No backup method available for: " + targetMethod);
        }
        if (staticMethod) {
            return backupMethod.invoke(null, args);
        }
        return backupMethod.invoke(receiver, args);
    }
}