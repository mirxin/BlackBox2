package xin.micro.blackbox.client.hook.proxies.global;

import android.util.Log;

import java.lang.reflect.Method;
import java.lang.reflect.Modifier;

import xin.micro.blackbox.lsplant.HookCallback;
import xin.micro.blackbox.lsplant.LSPlantHook;

/**
 * Small helper around {@link LSPlantHook} for hooking <b>static</b> framework methods.
 *
 * <p>BlackBox's Binder/Class {@code *InvocationStub} family can only proxy an <i>object</i> that
 * implements a hidden interface. Framework functionality that is exposed as static utility methods
 * (for example {@code Settings.Secure.getString}, {@code android.util.FeatureFlagUtils.isEnabled}
 * or {@code Class.forName}) cannot be reached that way. The upstream {@code top.niunaijun.blackbox}
 * snapshot contains several such hooks whose {@code getWho()} returns {@code null}, so they never
 * install anything. This helper installs them correctly through BlackBox's existing native lsplant
 * bridge instead.</p>
 *
 * <p>Only static methods are supported: {@code HookCallbackBridge} forwards a {@code null}
 * receiver, so an instance method could not invoke its original implementation.</p>
 */
public final class GlobalHookHelper {

    private static final String TAG = "GlobalHookHelper";

    private GlobalHookHelper() {
    }

    /**
     * Hooks {@code clazz#methodName(params)} when it exists. Never throws.
     *
     * @return true when the hook was installed.
     */
    public static boolean hookStatic(Class<?> clazz, String methodName, Class<?>[] params,
                                     HookCallback callback) {
        if (clazz == null || methodName == null || callback == null) {
            return false;
        }
        try {
            Method method = clazz.getDeclaredMethod(methodName, params);
            if (!Modifier.isStatic(method.getModifiers())) {
                Log.d(TAG, "skip non-static method: " + clazz.getName() + "#" + methodName);
                return false;
            }
            method.setAccessible(true);
            LSPlantHook.hookMethod(method, callback);
            Log.d(TAG, "hooked " + clazz.getName() + "#" + methodName);
            return true;
        } catch (Throwable t) {
            // Method absent on this ROM/API level - that is expected and must not abort injection.
            Log.d(TAG, "skip hook " + clazz.getName() + "#" + methodName + ": " + t);
            return false;
        }
    }

    /**
     * Hooks {@code className#methodName(params)} after resolving the class with the given loader.
     * Never throws.
     */
    public static boolean hookStatic(ClassLoader loader, String className, String methodName,
                                     Class<?>[] params, HookCallback callback) {
        try {
            Class<?> clazz = Class.forName(className, false, loader);
            return hookStatic(clazz, methodName, params, callback);
        } catch (Throwable t) {
            Log.d(TAG, "skip hook, class unavailable: " + className + ": " + t);
            return false;
        }
    }

    /**
     * Hooks every static method with the given name, regardless of its parameter list.
     *
     * @return the number of methods hooked.
     */
    public static int hookAllStaticNamed(Class<?> clazz, String methodName, HookCallback callback) {
        if (clazz == null || methodName == null || callback == null) {
            return 0;
        }
        int hooked = 0;
        for (Method method : clazz.getDeclaredMethods()) {
            if (!method.getName().equals(methodName) || !Modifier.isStatic(method.getModifiers())) {
                continue;
            }
            try {
                method.setAccessible(true);
                LSPlantHook.hookMethod(method, callback);
                hooked++;
            } catch (Throwable t) {
                Log.d(TAG, "skip hook " + clazz.getName() + "#" + methodName + ": " + t);
            }
        }
        return hooked;
    }

    /**
     * Whether a (possibly wrapped) throwable is Android's cross-identity check failure
     * ("Calling uid ... doesn't match source uid"). Android 12+ surfaces this from many
     * system calls when a virtual app passes its own {@code AttributionSource}.
     */
    public static boolean isUidMismatch(Throwable throwable) {
        Throwable current = throwable;
        int depth = 0;
        while (current != null && depth++ < 8) {
            String message = current.getMessage();
            if (message != null
                    && (message.contains("doesn't match source uid")
                    || (message.contains("Calling uid") && message.contains("source uid")))) {
                return true;
            }
            current = current.getCause();
        }
        return false;
    }
}
