package xin.micro.blackbox.client.hook.proxies.app;

import android.os.Build;
import android.os.WorkSource;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.ConstantHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

public final class AlarmManagerStub {

    private static final String TAG = "AlarmManagerStub";
    private static final String DESCRIPTOR = "android.app.IAlarmManager";
    private static final String SERVICE = "alarm";

    private AlarmManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; alarm hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("set", new SetHook());
            hooks.put("setTime", new ConstantHook(Boolean.FALSE));
            // void method: the correct answer is nothing, so the null result must be claimed.
            hooks.put("setTimeZone", new ConstantHook(null, true));

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register alarm hooks", t);
        }
    }

    private static Throwable rootCause(Throwable t) {
        Throwable c = t;
        while (c.getCause() != null && c.getCause() != c) {
            c = c.getCause();
        }
        return c;
    }

    // Rewrites callingPackage and clears WorkSource, then asks the real service.
    static final class SetHook extends BinderMethodHook {
        private static final String METHOD = "set";

        @Override
        protected Object beforeHook(Object[] args) {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N
                    && args != null && args.length > 0 && args[0] instanceof String) {
                args[0] = ClientCore.getInstance().getHostPackageName();
            }
            if (args != null) {
                for (int i = 0; i < args.length; i++) {
                    if (args[i] instanceof WorkSource) {
                        args[i] = null;
                        break;
                    }
                }
            }
            try {
                return NativeCalls.call(SERVICE, METHOD, args);
            } catch (Throwable e) {
                Log.w(TAG, "alarm set rejected: " + rootCause(e));
            }
            return null;
        }

        @Override
        protected boolean returnsNullResult() {
            // void set(): even a successful real call returns null and must still be claimed.
            return true;
        }
    }
}
