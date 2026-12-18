package xin.micro.blackbox.client.hook.proxies.clipboard;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.hook.proxies.ReplaceLastPkgHook;

/**
 * Clipboard service ({@code clipboard})，走 native binder 拦截。
 *
 * <p>Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.clipboard.ClipBoardStub}. Isolates the clipboard per virtual app
 * by rewriting the calling package to the host package.</p>
 *
 * <p>迁移后不再反射 {@code ClipboardManager.mService} / {@code ClipboardManagerOreo.mService} /
 * {@code sService}，也不再 {@code replaceSystemService}。</p>
 */
public final class ClipBoardStub {
    private static final String TAG = "ClipBoardStub";
    /**
     * AIDL 的 {@code DESCRIPTOR}。
     */
    private static final String DESCRIPTOR = "android.content.IClipboard";
    /**
     * ServiceManager 里的名字（{@code Context.CLIPBOARD_SERVICE}）。
     */
    private static final String SERVICE = "clipboard";

    private ClipBoardStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; clipboard hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("getPrimaryClip", new ReplaceLastPkgHook(SERVICE, "getPrimaryClip"));
            hooks.put("setPrimaryClip", new ReplaceLastPkgHook(SERVICE, "setPrimaryClip"));
            hooks.put("getPrimaryClipDescription",
                    new ReplaceLastPkgHook(SERVICE, "getPrimaryClipDescription"));
            hooks.put("hasPrimaryClip", new ReplaceLastPkgHook(SERVICE, "hasPrimaryClip"));
            hooks.put("addPrimaryClipChangedListener",
                    new ReplaceLastPkgHook(SERVICE, "addPrimaryClipChangedListener"));
            hooks.put("removePrimaryClipChangedListener",
                    new ReplaceLastPkgHook(SERVICE, "removePrimaryClipChangedListener"));
            hooks.put("hasClipboardText", new ReplaceLastPkgHook(SERVICE, "hasClipboardText"));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register clipboard hooks", t);
        }
    }

}
