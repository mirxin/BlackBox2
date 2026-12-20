package xin.micro.blackbox.client.hook.proxies.devicepolicy;

import android.content.ComponentName;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.ConstantHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/** IDevicePolicyManager: reports the guest as owner; rewrites package for encryption status. */
public final class DevicePolicyManagerStub {
    private static final String TAG = "DevicePolicyManagerStub";
    private static final String DESCRIPTOR = "android.app.admin.IDevicePolicyManager";
    private static final String SERVICE = "device_policy";

    private DevicePolicyManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; devicepolicy hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            // Values are read when the hook fires: the guest package name is null during HookManager.init().
            hooks.put("getDeviceOwnerComponent", new VirtualPackageComponentHook());
            hooks.put("getStorageEncryptionStatus", new RewriteFirstArgHook());
            hooks.put("getDeviceOwnerName", new VirtualPackageNameHook());
            hooks.put("getProfileOwnerName", new VirtualPackageNameHook());
            hooks.put("isDeviceProvisioned", new ConstantHook(Boolean.TRUE));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register devicepolicy hooks", t);
        }
    }

    /** getDeviceOwnerComponent -> the guest's own ComponentName (package resolved lazily). */
    static final class VirtualPackageComponentHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            return new ComponentName(BClient.getVPackageName(), "");
        }
    }

    /** getDeviceOwnerName / getProfileOwnerName -> guest package name. */
    static final class VirtualPackageNameHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            return BClient.getVPackageName();
        }
    }

    /** getStorageEncryptionStatus(callerPackage, userHandle): replace arg 0 and ask the real service. */
    static final class RewriteFirstArgHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0) {
                args[0] = ClientCore.getInstance().getHostPackageName();
            }
            return NativeCalls.callUnchecked(SERVICE, "getStorageEncryptionStatus", args);
        }
    }
}
