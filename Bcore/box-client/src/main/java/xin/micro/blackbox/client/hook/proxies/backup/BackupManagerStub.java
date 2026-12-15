package xin.micro.blackbox.client.hook.proxies.backup;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/**
 * Backup service ({@code backup})，走 native binder 拦截。
 *
 * <p>Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.backup.BackupManagerStub}. Backup callbacks are swallowed and
 * transports appear empty.</p>
 *
 * <p><b>AIDL 方法名核对（AOSP 16 / rec）</b>：旧代码里的
 * {@code setBackupProvisioned} / {@code fullTransportBackup} / {@code fullBackup} /
 * {@code fullRestore} / {@code beginRestoreSession} / {@code selectBackupTransportAsync} /
 * {@code updateTransportAttributes} 在 rec 的 {@code IBackupManager.aidl} 中已不存在（被
 * {@code *ForUser} 版本或其它接口取代）。这些名字无法登记（登记了也永远匹配不到），这里只
 * 保留仍存在的方法。{@code selectBackupTransport} / {@code getCurrentTransport} 仍存在，
 * 继续按旧语义返回 null。</p>
 */
public final class BackupManagerStub {
    private static final String TAG = "BackupManagerStub";
    /** AIDL 的 {@code DESCRIPTOR}。 */
    private static final String DESCRIPTOR = "android.app.backup.IBackupManager";
    /** ServiceManager 里的名字。 */
    private static final String SERVICE = "backup";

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
            // void 方法：直接吞掉（截断）。ConstantHook(null, true) 让 null 也认领。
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
            Log.e(TAG, "unable to register backup hooks", t);
        }
    }

    /** 固定返回值；{@code interceptNull} 用于「正确答案就是 null」或 void 方法。 */
    static final class ConstantHook extends BinderMethodHook {
        private final Object result;
        private final boolean interceptNull;

        ConstantHook(Object result) {
            this(result, false);
        }

        ConstantHook(Object result, boolean interceptNull) {
            this.result = result;
            this.interceptNull = interceptNull;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            return result;
        }

        @Override
        protected boolean returnsNullResult() {
            return interceptNull;
        }
    }
}
