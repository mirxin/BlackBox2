package xin.micro.blackbox.client.hook.proxies.app;

import android.util.Log;

import java.lang.reflect.Method;
import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.HookUtils;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

// LocaleManagerService (Android 13+) checks callingUid == getPackageUid(packageName);
// rewrite the package arg to the host so guest calls do not throw SecurityException.
public final class LocaleManagerStub {

    private static final String TAG = "LocaleManagerStub";
    private static final String DESCRIPTOR = "android.app.ILocaleManager";
    private static final String SERVICE = "locale";

    private LocaleManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.i(TAG, DESCRIPTOR + " is absent on this ROM, skip");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            put(hooks, interfaceClass, "setApplicationLocales");
            put(hooks, interfaceClass, "getApplicationLocales");

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register locale hooks", t);
        }
    }

    private static void put(Map<String, BinderMethodHook> hooks, Class<?> interfaceClass,
                            String name) {
        final Method method = HookUtils.findMethod(interfaceClass, name);
        if (method == null) {
            Log.i(TAG, DESCRIPTOR + " has no " + name + " on this ROM, skip");
            return;
        }
        hooks.put(name, new RewritePackageNameHook(name));
    }

    static final class RewritePackageNameHook extends BinderMethodHook {

        private final String method;

        RewritePackageNameHook(String method) {
            this.method = method;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof String) {
                args[0] = ClientCore.getInstance().getHostPackageName();
            }
            return NativeCalls.callQuietly(SERVICE, method, args);
        }

        @Override
        protected boolean returnsNullResult() {
            // Claim even on failure: forwarding the un-rewritten guest package throws SecurityException.
            return true;
        }
    }
}
