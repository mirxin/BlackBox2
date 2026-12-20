package xin.micro.blackbox.client.hook.proxies.vibrator;

import android.os.Process;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/** IVibratorManagerService (Android 12+): rewrites uid/opPkg to the host identity. */
public final class VibratorManagerStub {
    private static final String TAG = "VibratorManagerStub";
    private static final String DESCRIPTOR = "android.os.IVibratorManagerService";
    private static final String SERVICE = "vibrator_manager";

    private VibratorManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; vibrator manager hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            // signatures are (uid, opPkg, ...)
            hooks.put("vibrate", new VibrateHook("vibrate"));
            hooks.put("setAlwaysOnEffect", new VibrateHook("setAlwaysOnEffect"));
            // cancelVibrate needs no identity check; let the real service handle it
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register vibrator manager hooks", t);
        }
    }

    /** Rewrites uid (arg 0) and the first opPkg String, then asks the real service. */
    static final class VibrateHook extends BinderMethodHook {
        private final String method;

        VibrateHook(String method) {
            this.method = method;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null) {
                if (args.length > 0 && args[0] instanceof Integer) {
                    args[0] = Process.myUid();
                }
                for (int i = 1; i < args.length; i++) {
                    if (args[i] instanceof String) {
                        args[i] = ClientCore.getInstance().getHostPackageName();
                        break;
                    }
                }
            }
            return NativeCalls.callUnchecked(SERVICE, method, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
