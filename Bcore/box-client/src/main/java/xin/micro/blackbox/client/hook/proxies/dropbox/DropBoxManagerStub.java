package xin.micro.blackbox.client.hook.proxies.dropbox;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.hook.proxies.ConstantHook;

/**
 * DropBox service ({@code dropbox})，走 native binder 拦截。
 *
 * <p>Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.dropbox.DropBoxManagerStub}. Prevents a vapp from reading the
 * system dropbox (crash/ANR logs leaking other apps).</p>
 *
 * <p>迁移后不再写 {@code ServiceManager.sCache}，也不再反射写 {@code DropBoxManager.mService}。</p>
 */
public final class DropBoxManagerStub {
    private static final String TAG = "DropBoxManagerStub";
    /**
     * AIDL 的 {@code DESCRIPTOR}（注意在 {@code com.android.internal.os} 包下）。
     */
    private static final String DESCRIPTOR = "com.android.internal.os.IDropBoxManagerService";
    /**
     * ServiceManager 里的名字（{@code Context.DROPBOX_SERVICE}）。
     */
    private static final String SERVICE = "dropbox";

    private DropBoxManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; dropbox hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("getNextEntry", new ConstantHook(null, true));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register dropbox hooks", t);
        }
    }

}
