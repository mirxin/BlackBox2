package xin.micro.blackbox.client.hook.proxies.global;

import android.util.Log;

import java.lang.reflect.Method;

import xin.micro.blackbox.client.config.DeviceConfig;
import xin.micro.blackbox.client.hook.IInjectHook;
import xin.micro.blackbox.lsplant.HookCallback;
import xin.micro.blackbox.lsplant.HookHandle;
import xin.micro.blackbox.share.process.ProcessCore;

/**
 * Localised port of the upstream snapshot's {@code service/ClassLoaderProxy}.
 *
 * <p>The upstream class was a {@code ClassInvocationStub} with an empty {@code getWho()}/
 * {@code inject()}, so none of its {@code loadClass}/{@code findClass}/{@code forName} hooks ever
 * ran; it also returned {@code null} from {@code loadClass} (violating the
 * {@code ClassNotFoundException} contract) and depended on a {@code DexFileRecovery} class that does
 * not exist anywhere. Only its two sound ideas are kept here, re-implemented on the static entry
 * point that BlackBox can actually hook, {@code Class.forName}:</p>
 *
 * <ul>
 *     <li><b>Fallback resolution</b> - if the caller's loader cannot find a class, retry with the
 *     host and system loaders before giving up. Guest class loaders occasionally lose parent links
 *     (hardened/packed apps), which normally surfaces as a {@code NoClassDefFoundError}.</li>
 *     <li><b>Test-only class blocklist</b> - a few test/device-probing classes
 *     ({@code org.robolectric.*}, {@code kotlinx.coroutines.test.*}, MediaTek perf-hal factories)
 *     are rejected with a proper {@code ClassNotFoundException}. Production classes such as
 *     {@code androidx.datastore.*} are deliberately <b>not</b> blocked, unlike upstream.</li>
 * </ul>
 */
public class ClassLoaderStub implements IInjectHook {

    private static final String TAG = "ClassLoaderStub";

    private static final String[] BLOCKED_PREFIXES = new String[]{
            "org.robolectric",
            "kotlinx.coroutines.test",
            "TestMainDispatcherFactory",
            "com.mediatek.perfservice",
            "com.mediatek.powerhalmgr",
            "PerfServiceWrapper",
            "PowerHalMgrFactory",
    };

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
        if (!DeviceConfig.get().enableClassLoaderCompat) {
            return;
        }
        synchronized (ClassLoaderStub.class) {
            if (sInstalled) {
                return;
            }
            try {
                HookCallback callback = new ForNameCallback();
                int hooked = 0;
                hooked += bool(GlobalHookHelper.hookStatic(Class.class, "forName",
                        new Class<?>[]{String.class}, callback));
                hooked += bool(GlobalHookHelper.hookStatic(Class.class, "forName",
                        new Class<?>[]{String.class, boolean.class, ClassLoader.class}, callback));
                sInstalled = hooked > 0;
                Log.d(TAG, "installed Class.forName hooks: " + hooked);
            } catch (Throwable t) {
                Log.w(TAG, "install failed", t);
            }
        }
    }

    /** Public so provider installation can reuse the same policy. */
    public static boolean isProblematicClass(String className) {
        if (className == null || className.isEmpty()) {
            return false;
        }
        for (String prefix : BLOCKED_PREFIXES) {
            if (className.contains(prefix)) {
                return true;
            }
        }
        return false;
    }

    private static int bool(boolean value) {
        return value ? 1 : 0;
    }

    private static final class ForNameCallback implements HookCallback {
        @Override
        public Object onHooked(HookHandle handle, Object receiver, Object[] args) throws Throwable {
            String className = (args != null && args.length > 0 && args[0] instanceof String)
                    ? (String) args[0] : null;

            if (DeviceConfig.get().blockProblematicClasses && isProblematicClass(className)) {
                Log.w(TAG, "blocked test/dev class: " + className);
                throw new ClassNotFoundException(className);
            }

            try {
                return handle.invokeOriginal(receiver, args);
            } catch (Throwable t) {
                Throwable cause = unwrap(t);
                if (cause instanceof ClassNotFoundException || cause instanceof NoClassDefFoundError) {
                    Class<?> fallback = loadFromFallback(className);
                    if (fallback != null) {
                        Log.d(TAG, "resolved " + className + " via fallback loader");
                        return fallback;
                    }
                }
                throw t;
            }
        }

        private Throwable unwrap(Throwable throwable) {
            Throwable current = throwable;
            int depth = 0;
            while (current instanceof java.lang.reflect.InvocationTargetException
                    && current.getCause() != null && depth++ < 8) {
                current = current.getCause();
            }
            return current;
        }

        private Class<?> loadFromFallback(String className) {
            if (className == null) {
                return null;
            }
            ClassLoader hostLoader = null;
            try {
                hostLoader = ProcessCore.getInstance().getContext().getClassLoader();
            } catch (Throwable ignored) {
            }
            Class<?> result = tryLoad(hostLoader, className);
            if (result != null) {
                return result;
            }
            return tryLoad(ClassLoader.getSystemClassLoader(), className);
        }

        private Class<?> tryLoad(ClassLoader loader, String className) {
            if (loader == null) {
                return null;
            }
            try {
                return loader.loadClass(className);
            } catch (Throwable ignored) {
                return null;
            }
        }
    }
}
