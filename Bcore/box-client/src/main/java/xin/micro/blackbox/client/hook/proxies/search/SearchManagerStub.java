package xin.micro.blackbox.client.hook.proxies.search;

import android.content.ComponentName;
import android.content.Context;
import android.os.IBinder;
import android.util.Log;

import java.lang.reflect.Method;
import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.managers.BPackageManager;

/** ISearchManager: hides searchable info of real (non-virtual) activities. */
public final class SearchManagerStub {
    private static final String TAG = "SearchManagerStub";
    private static final String DESCRIPTOR = "android.app.ISearchManager";
    private static final String SERVICE = Context.SEARCH_SERVICE;

    private SearchManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; search hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("launchAssist", new ForwardHook("launchAssist"));
            hooks.put("getSearchableInfo", new GetSearchableInfoHook());

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register search hooks", t);
        }
    }

    private static boolean realComponentExists(ComponentName component) {
        if (component == null || component.getPackageName() == null) {
            return false;
        }
        // Per-package queries now hit virtual components, so check virtual packages first.
        if (BPackageManager.get().isInstalled(component.getPackageName(), BClient.getUserId())) {
            return false;
        }
        final Object pm = realPackageManager();
        if (pm == null) {
            return false;
        }
        try {
            Method m;
            try {
                m = pm.getClass().getMethod("getActivityInfo", ComponentName.class, long.class,
                        int.class);
                return m.invoke(pm, component, 0L, BClient.getUserId()) != null;
            } catch (NoSuchMethodException e) {
                m = pm.getClass().getMethod("getActivityInfo", ComponentName.class, int.class,
                        int.class);
                return m.invoke(pm, component, 0, BClient.getUserId()) != null;
            }
        } catch (Throwable t) {
            return false;
        }
    }

    /** Real IPackageManager ($Stub$Proxy), or null when unavailable. */
    private static Object realPackageManager() {
        try {
            final IBinder binder = NativeCalls.binderOf("package");
            if (binder == null) {
                return null;
            }
            final Method asInterface = Class.forName("android.content.pm.IPackageManager$Stub")
                    .getMethod("asInterface", IBinder.class);
            return asInterface.invoke(null, binder);
        } catch (Throwable t) {
            Log.w(TAG, "unable to resolve the real IPackageManager", t);
            return null;
        }
    }

    /** Plain forwarding (old StaticMethodHook equivalent). */
    static final class ForwardHook extends BinderMethodHook {
        private final String methodName;

        ForwardHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            return NativeCalls.callQuietly(SERVICE, methodName, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /** getSearchableInfo(in ComponentName): null for real components, else ask real service. */
    static final class GetSearchableInfoHook extends BinderMethodHook {
        private static final String METHOD = "getSearchableInfo";

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof ComponentName
                    && realComponentExists((ComponentName) args[0])) {
                return null;
            }
            return NativeCalls.callQuietly(SERVICE, METHOD, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
