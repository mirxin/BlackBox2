package xin.micro.blackbox.client.hook.proxies.global;

import android.util.Log;

import java.lang.reflect.Method;

import xin.micro.blackbox.client.hook.IInjectHook;
import xin.micro.blackbox.lsplant.HookCallback;
import xin.micro.blackbox.lsplant.HookHandle;

/**
 * Ported from the upstream snapshot's {@code service/FeatureFlagUtilsProxy} (which was an inert
 * {@code ClassInvocationStub} with {@code getWho() == null}).
 *
 * <p>Android 12+ validates the caller identity carried by an {@code AttributionSource} inside many
 * framework entry points. {@code android.util.FeatureFlagUtils} is read very early during app
 * startup, sometimes before BlackBox has rewritten the attribution source, and a mismatch throws
 * {@code SecurityException("Calling uid ... doesn't match source uid")} which aborts the process.
 * The getters are hooked so that this specific failure degrades to the caller-supplied default
 * instead of crashing, while every other result stays untouched.</p>
 */
public class FeatureFlagUtilsStub implements IInjectHook {

    private static final String TAG = "FeatureFlagUtilsStub";
    private static final String CLASS_NAME = "android.util.FeatureFlagUtils";

    private static volatile boolean sInstalled;

    @Override
    public void injectHook() {
        install();
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    public static void install() {
        if (sInstalled) {
            return;
        }
        synchronized (FeatureFlagUtilsStub.class) {
            if (sInstalled) {
                return;
            }
            try {
                Class<?> clazz = Class.forName(CLASS_NAME);
                HookCallback callback = new SafeGetterCallback();
                int hooked = 0;
                hooked += GlobalHookHelper.hookAllStaticNamed(clazz, "isEnabled", callback);
                hooked += GlobalHookHelper.hookAllStaticNamed(clazz, "isGloballyEnabled", callback);
                hooked += GlobalHookHelper.hookAllStaticNamed(clazz, "getString", callback);
                hooked += GlobalHookHelper.hookAllStaticNamed(clazz, "getInt", callback);
                hooked += GlobalHookHelper.hookAllStaticNamed(clazz, "getLong", callback);
                hooked += GlobalHookHelper.hookAllStaticNamed(clazz, "getFloat", callback);
                sInstalled = hooked > 0;
                Log.d(TAG, "installed FeatureFlagUtils hooks: " + hooked);
            } catch (Throwable t) {
                Log.w(TAG, "install failed", t);
            }
        }
    }

    private static final class SafeGetterCallback implements HookCallback {
        @Override
        public Object onHooked(HookHandle handle, Object receiver, Object[] args) throws Throwable {
            try {
                return handle.invokeOriginal(receiver, args);
            } catch (Throwable t) {
                if (GlobalHookHelper.isUidMismatch(t)) {
                    Log.w(TAG, "uid mismatch in FeatureFlagUtils#"
                            + handle.getTargetMethod().getName() + ", returning safe default");
                    return safeDefault(handle.getTargetMethod(), args);
                }
                throw t;
            }
        }

        /**
         * Mirrors the shape of the {@code getString/getInt/getLong/getFloat} defaults: the caller
         * always passes its default as the last argument, so reuse it when the flag cannot be read.
         */
        private Object safeDefault(Method method, Object[] args) {
            Class<?> type = method.getReturnType();
            if (type == boolean.class || type == Boolean.class) {
                return false;
            }
            Object last = (args != null && args.length > 0) ? args[args.length - 1] : null;
            if (type == String.class) {
                return last instanceof String ? last : null;
            }
            if (type == int.class || type == Integer.class) {
                return last instanceof Integer ? last : 0;
            }
            if (type == long.class || type == Long.class) {
                return last instanceof Long ? last : 0L;
            }
            if (type == float.class || type == Float.class) {
                return last instanceof Float ? last : 0f;
            }
            return null;
        }
    }
}
