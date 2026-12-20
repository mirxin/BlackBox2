package xin.micro.blackbox.client.hook.proxies.clipboard;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.ReplaceLastPkgHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/** IClipboard: rewrites the last argument (calling package) to the host package. */
public final class ClipBoardStub {
    private static final String TAG = "ClipBoardStub";
    private static final String DESCRIPTOR = "android.content.IClipboard";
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
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register clipboard hooks", t);
        }
    }
}
