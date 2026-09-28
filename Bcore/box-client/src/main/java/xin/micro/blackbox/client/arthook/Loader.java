package xin.micro.blackbox.client.arthook;

import android.util.Log;

import java.lang.reflect.Method;
import java.lang.reflect.Modifier;

import xin.micro.blackbox.lsplant.HookCallback;
import xin.micro.blackbox.lsplant.HookHandle;
import xin.micro.blackbox.lsplant.LSPlantHook;

public final class Loader {

    private static final String TAG_PREFIX = "VA-";

    private Loader() {
    }

    public static void hookLog() {
        hookLogMethod("v", String.class, String.class);
        hookLogMethod("v", String.class, String.class, Throwable.class);
        hookLogMethod("d", String.class, String.class);
        hookLogMethod("d", String.class, String.class, Throwable.class);
        hookLogMethod("i", String.class, String.class);
        hookLogMethod("i", String.class, String.class, Throwable.class);
        hookLogMethod("w", String.class, String.class);
        hookLogMethod("w", String.class, String.class, Throwable.class);
        hookLogMethod("w", String.class, Throwable.class);
        hookLogMethod("e", String.class, String.class);
        hookLogMethod("e", String.class, String.class, Throwable.class);
        hookLogMethod("wtf", String.class, String.class);
        hookLogMethod("wtf", String.class, String.class, Throwable.class);
        hookLogMethod("wtf", String.class, Throwable.class);
        // hookLogMethod("println", int.class, String.class, String.class); // 见下方说明
    }

    private static void hookLogMethod(String name, Class<?>... parameterTypes) {
        try {
            Method method = Log.class.getDeclaredMethod(name, parameterTypes);
            if (!Modifier.isStatic(method.getModifiers())) {
                return;
            }

            LSPlantHook.hookMethod(method, new HookCallback() {
                @Override
                public Object onHooked(HookHandle handle, Object receiver, Object[] args) throws Throwable {
                    // 1) 给 tag 加前缀
                    if (args != null && args.length > 0 && args[0] instanceof String) {
                        args[0] = TAG_PREFIX + args[0];
                    }

                    // 2) 关键：手动调用原方法，并返回它的返回值
                    return handle.invokeOriginal(receiver, args);
                }
            });
        } catch (Throwable ignored) {
            // 某些方法可能不存在或 Hook 失败，忽略即可
        }
    }
}