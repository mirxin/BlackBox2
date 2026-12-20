package xin.micro.blackbox.client.hook.proxies.appops;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.hook.proxies.appos.AppOpsManagerStub;

public final class SmtOpsManagerStub {

    private static final String TAG = "SmtOpsManagerStub";
    private static final String SERVICE = "smtops";
    private static final String DESCRIPTOR = "com.android.internal.app.ISmtOpsService";

    private SmtOpsManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.i(TAG, DESCRIPTOR + " is absent on this ROM, skip");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            AppOpsManagerStub.bindHooks(hooks, interfaceClass, SERVICE, DESCRIPTOR);
            if (hooks.isEmpty()) {
                Log.i(TAG, "no matching smtops methods on this ROM, skip");
                return;
            }
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register smtops hooks", t);
        }
    }
}
