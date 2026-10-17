package xin.micro.blackbox.lsplant;

import androidx.annotation.Keep;

import java.lang.reflect.Method;

public final class LSPlantHook {
    private static final String TAG = "LSPlantHook";

    private LSPlantHook() {
    }

    public static HookHandle hookMethod(Method method, HookCallback callback) {
        if (method == null) {
            throw new NullPointerException("method == null");
        }
        if (callback == null) {
            throw new NullPointerException("callback == null");
        }

        // 先创建 handle 占位，再 nativeHook，最后回填 backup
        HookHandle handle = new HookHandle(method, null);
        HookCallbackBridge bridge = new HookCallbackBridge(callback, handle);
        try {
            Method callbackMethod = HookCallbackBridge.class.getDeclaredMethod("callback", Object[].class);
            Object backup = nativeHookMethod(method, bridge, callbackMethod);
            if (backup == null) {
                throw new IllegalStateException("LSPlant hook failed: " + method);
            }
            handle.setBackupMethod(backup);
            return handle;
        } catch (NoSuchMethodException e) {
            throw new IllegalStateException("Bridge callback method missing", e);
        }
    }

    public static boolean isHooked(Method method) {
        if (method == null) {
            throw new NullPointerException("method == null");
        }
        return nativeIsHooked(method);
    }

    public static boolean unhookMethod(Method method) {
        if (method == null) {
            throw new NullPointerException("method == null");
        }
        return nativeUnhookMethod(method);
    }

    @Keep
    private static native Object nativeHookMethod(Method method, Object hooker, Method callback); // hooker = 上下文对象

    @Keep
    private static native boolean nativeUnhookMethod(Method method);

    @Keep
    private static native boolean nativeIsHooked(Method method);
}