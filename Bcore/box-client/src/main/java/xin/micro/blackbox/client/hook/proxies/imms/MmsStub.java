package xin.micro.blackbox.client.hook.proxies.imms;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.ReplacePkgHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/** IMms: rewrites calling package for send/download/draft operations. */
public final class MmsStub {
    private static final String TAG = "MmsStub";
    private static final String DESCRIPTOR = "com.android.internal.telephony.IMms";
    private static final String SERVICE = "imms";

    private MmsStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; mms hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            // callingPackage is argument 1 in these three signatures
            hooks.put("sendMessage", new ReplaceIndexPkgHook("sendMessage", 1));
            hooks.put("downloadMessage", new ReplaceIndexPkgHook("downloadMessage", 1));
            hooks.put("importTextMessage",
                    new ReplacePkgHook(SERVICE, "importTextMessage", ReplacePkgHook.FIRST));
            hooks.put("importMultimediaMessage",
                    new ReplacePkgHook(SERVICE, "importMultimediaMessage", ReplacePkgHook.FIRST));
            hooks.put("deleteStoredMessage",
                    new ReplacePkgHook(SERVICE, "deleteStoredMessage", ReplacePkgHook.FIRST));
            hooks.put("deleteStoredConversation",
                    new ReplacePkgHook(SERVICE, "deleteStoredConversation", ReplacePkgHook.FIRST));
            hooks.put("updateStoredMessageStatus",
                    new ReplacePkgHook(SERVICE, "updateStoredMessageStatus", ReplacePkgHook.FIRST));
            hooks.put("archiveStoredConversation",
                    new ReplacePkgHook(SERVICE, "archiveStoredConversation", ReplacePkgHook.FIRST));
            hooks.put("addTextMessageDraft",
                    new ReplacePkgHook(SERVICE, "addTextMessageDraft", ReplacePkgHook.FIRST));
            hooks.put("addMultimediaMessageDraft",
                    new ReplacePkgHook(SERVICE, "addMultimediaMessageDraft", ReplacePkgHook.FIRST));
            hooks.put("sendStoredMessage", new ReplaceIndexPkgHook("sendStoredMessage", 1));
            hooks.put("setAutoPersisting",
                    new ReplacePkgHook(SERVICE, "setAutoPersisting", ReplacePkgHook.FIRST));

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register mms hooks", t);
        }
    }

    /** Replaces the String argument at a fixed index and asks the real service. */
    static final class ReplaceIndexPkgHook extends BinderMethodHook {
        private final String methodName;
        private final int index;
        private final ThreadLocal<Boolean> intercepted = new ThreadLocal<>();

        ReplaceIndexPkgHook(String methodName, int index) {
            this.methodName = methodName;
            this.index = index;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            intercepted.remove();
            if (args == null || index < 0 || index >= args.length
                    || !(args[index] instanceof String)) {
                return null;
            }
            args[index] = ClientCore.getInstance().getHostPackageName();
            final Object result = NativeCalls.callQuietly(SERVICE, methodName, args);
            if (result == null) {
                intercepted.set(Boolean.TRUE);
            }
            return result;
        }

        @Override
        protected boolean returnsNullResult() {
            final Boolean hit = intercepted.get();
            intercepted.remove();
            return Boolean.TRUE.equals(hit);
        }
    }
}
