package xin.micro.blackbox.client.hook.proxies.imms;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.share.process.ProcessCore;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.imms.MmsStub}.
 *
 * <p>MMS service. Rewrites the calling package for sending/downloading and draft operations.</p>
 */
public final class MmsStub {
    private static final String TAG = "MmsStub";
    /** AIDL 的 {@code DESCRIPTOR}。 */
    private static final String DESCRIPTOR = "com.android.internal.telephony.IMms";
    /** ServiceManager 里的名字。 */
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
            // sendMessage / downloadMessage / sendStoredMessage：第二个参数（下标 1）是 callingPkg。
            hooks.put("sendMessage", new ReplaceIndexPkgHook("sendMessage", 1));
            hooks.put("downloadMessage", new ReplaceIndexPkgHook("downloadMessage", 1));
            hooks.put("importTextMessage", new ReplaceFirstPkgHook("importTextMessage"));
            hooks.put("importMultimediaMessage", new ReplaceFirstPkgHook("importMultimediaMessage"));
            hooks.put("deleteStoredMessage", new ReplaceFirstPkgHook("deleteStoredMessage"));
            hooks.put("deleteStoredConversation", new ReplaceFirstPkgHook("deleteStoredConversation"));
            hooks.put("updateStoredMessageStatus",
                    new ReplaceFirstPkgHook("updateStoredMessageStatus"));
            hooks.put("archiveStoredConversation",
                    new ReplaceFirstPkgHook("archiveStoredConversation"));
            hooks.put("addTextMessageDraft", new ReplaceFirstPkgHook("addTextMessageDraft"));
            hooks.put("addMultimediaMessageDraft",
                    new ReplaceFirstPkgHook("addMultimediaMessageDraft"));
            hooks.put("sendStoredMessage", new ReplaceIndexPkgHook("sendStoredMessage", 1));
            hooks.put("setAutoPersisting", new ReplaceFirstPkgHook("setAutoPersisting"));

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register mms hooks", t);
        }
    }

    /** 旧 ReplaceCallingPkgMethodHook：换第一个「装着」的包名，代问真实服务。 */
    static final class ReplaceFirstPkgHook extends BinderMethodHook {
        private final String methodName;
        private final ThreadLocal<Boolean> intercepted = new ThreadLocal<>();

        ReplaceFirstPkgHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            intercepted.remove();
            if (MethodParameterUtils.replaceFirstAppPkg(args) == null) {
                return null;
            }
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

    /** 旧 ReplaceSpecPkgMethodHook(name, 1)：改指定下标的包名，代问真实服务。 */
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
            args[index] = ProcessCore.getInstance().getHostPackageName();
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
