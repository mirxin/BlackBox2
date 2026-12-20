package xin.micro.blackbox.client.hook.proxies.backup;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.ConstantHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/** IBackupManager: backup callbacks swallowed, transports appear empty. */
public final class BackupManagerStub {
    private static final String TAG = "BackupManagerStub";
    private static final String DESCRIPTOR = "android.app.backup.IBackupManager";

    private BackupManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; backup hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("dataChanged", new ConstantHook(null, true));
            hooks.put("clearBackupData", new ConstantHook(null, true));
            hooks.put("agentConnected", new ConstantHook(null, true));
            hooks.put("agentDisconnected", new ConstantHook(null, true));
            hooks.put("restoreAtInstall", new ConstantHook(null, true));
            hooks.put("setBackupEnabled", new ConstantHook(null, true));
            hooks.put("backupNow", new ConstantHook(null, true));
            hooks.put("acknowledgeFullBackupOrRestore", new ConstantHook(null, true));
            hooks.put("getCurrentTransport", new ConstantHook(null, true));
            hooks.put("listAllTransports", new ConstantHook(new String[0]));
            hooks.put("selectBackupTransport", new ConstantHook(null, true));
            hooks.put("isBackupEnabled", new ConstantHook(Boolean.FALSE));
            hooks.put("setBackupPassword", new ConstantHook(Boolean.TRUE));
            hooks.put("hasBackupPassword", new ConstantHook(Boolean.FALSE));

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register backup hooks", t);
        }
    }
}
