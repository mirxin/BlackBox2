package xin.micro.blackbox.client.hook.proxies.miui;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.ConstantHook;
import xin.micro.blackbox.client.hook.HookUtils;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/** MIUI vendor security service; skipped silently on non-MIUI ROMs. */
public final class MiuiSecurityStub {
    private static final String TAG = "MiuiSecurityStub";
    private static final String FALLBACK_DESCRIPTOR = "miui.security.ISecurityManager";
    private static final String SERVICE = "miui.security.SecurityManager";

    private MiuiSecurityStub() {
    }

    public static void register() {
        final String descriptor = HookUtils.resolveDescriptor(TAG, SERVICE, FALLBACK_DESCRIPTOR);
        final Class<?> interfaceClass = NativeCalls.interfaceOf(descriptor);
        if (interfaceClass == null) {
            Log.i(TAG, descriptor + " unavailable; MIUI security hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("setAppPrivacyStatus", new ConstantHook(Boolean.TRUE));
            hooks.put("getAppPrivacyStatus", new ConstantHook(0));
            hooks.put("setAppPermissionControlOpen", new ConstantHook(Boolean.TRUE));
            hooks.put("isAppPermissionControlOpen", new ConstantHook(Boolean.FALSE));
            hooks.put("actuallyCheckPermission", new ConstantHook(0));
            hooks.put("setWakeUpTime", new ConstantHook(Boolean.TRUE));
            hooks.put("getWakeUpTime", new ConstantHook(0L));
            hooks.put("setTrackWakeUp", new ConstantHook(Boolean.TRUE));
            hooks.put("isTrackWakeUp", new ConstantHook(Boolean.FALSE));
            hooks.put("setGameMode", new ConstantHook(Boolean.TRUE));
            hooks.put("isGameMode", new ConstantHook(Boolean.FALSE));
            hooks.put("pushNewNotification", new ConstantHook(Boolean.TRUE));
            hooks.put("isAllowStartActivity", new ConstantHook(Boolean.TRUE));
            hooks.put("setAppRunningControlEnabled", new ConstantHook(Boolean.TRUE));
            hooks.put("getAppRunningControlEnabled", new ConstantHook(Boolean.FALSE));
            hooks.put("checkAccessControl", new ConstantHook(Boolean.TRUE));
            hooks.put("saveIcon", new ConstantHook(Boolean.TRUE));
            hooks.put("getIcon", new ConstantHook(null, true));
            hooks.put("isValidDevice", new ConstantHook(Boolean.TRUE));
            hooks.put("checkSmsBlocked", new ConstantHook(Boolean.FALSE));
            hooks.put("setCurrentUserId", new ConstantHook(Boolean.TRUE));
            hooks.put("getCurrentUserId", new ConstantHook(0));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(descriptor, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register MIUI security hooks", t);
        }
    }
}
