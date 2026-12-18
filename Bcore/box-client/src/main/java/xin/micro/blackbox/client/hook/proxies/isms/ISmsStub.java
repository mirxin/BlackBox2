package xin.micro.blackbox.client.hook.proxies.isms;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.isms.ISmsStub}.
 *
 * <p>SMS service. Rewrites the calling package for the per-subscriber API variants so a vapp cannot
 * send/read SMS as another package. 这些方法第二个参数都是 callingPackage，必须换成宿主包名，
 * 否则 TelephonyRegistry 的包名校验会抛 SecurityException。</p>
 *
 * <p>旧代码里还有两个 {@code *WithSelfPermissions} 方法名，Android 16 的 {@code ISms.aidl}
 * 中已不存在，按契约不登记（登记了也永远不命中）。</p>
 */
public final class ISmsStub {
    private static final String TAG = "ISmsStub";
    /**
     * AIDL 的 {@code DESCRIPTOR}。
     */
    private static final String DESCRIPTOR = "com.android.internal.telephony.ISms";
    /**
     * ServiceManager 里的名字。
     */
    private static final String SERVICE = "isms";

    private ISmsStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; sms hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            // 注册的方法名与 AOSP ISms.aidl 的 M+ 签名一一对应（第二个参数是 callingPackage）。
            hooks.put("getAllMessagesFromIccEfForSubscriber",
                    new ReplaceIndexPkgHook("getAllMessagesFromIccEfForSubscriber"));
            hooks.put("updateMessageOnIccEfForSubscriber",
                    new ReplaceIndexPkgHook("updateMessageOnIccEfForSubscriber"));
            hooks.put("copyMessageToIccEfForSubscriber",
                    new ReplaceIndexPkgHook("copyMessageToIccEfForSubscriber"));
            hooks.put("sendDataForSubscriber",
                    new ReplaceIndexPkgHook("sendDataForSubscriber"));
            hooks.put("sendTextForSubscriber",
                    new ReplaceIndexPkgHook("sendTextForSubscriber"));
            hooks.put("sendMultipartTextForSubscriber",
                    new ReplaceIndexPkgHook("sendMultipartTextForSubscriber"));
            hooks.put("sendStoredText", new ReplaceIndexPkgHook("sendStoredText"));
            hooks.put("sendStoredMultipartText",
                    new ReplaceIndexPkgHook("sendStoredMultipartText"));

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register sms hooks", t);
        }
    }

    /**
     * 把第 {@code index} 个参数（callingPackage）换成宿主包名，再用改写后的参数代问真实服务。
     *
     * <p>旧实现是 {@code ReplaceSpecPkgMethodHook(name, 1)}：改 args[1] 后 {@code method.invoke}。
     * native 拦截下 args 只是解码副本，改了不影响转发，因此必须自己调 {@link NativeCalls}。
     * 返回 void 的方法在认领时必须显式声明（ThreadLocal 记「本次已代问」），否则 native 会把
     * 原始事务再转发一遍。</p>
     */
    static final class ReplaceIndexPkgHook extends BinderMethodHook {
        /**
         * callingPackage 在 ISms M+ 签名里固定是第二个参数（下标 1）。
         */
        private static final int INDEX = 1;

        private final String methodName;
        private final ThreadLocal<Boolean> intercepted = new ThreadLocal<>();

        ReplaceIndexPkgHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            intercepted.remove();
            if (args == null || args.length <= INDEX || !(args[INDEX] instanceof String)) {
                // 签名对不上：不认领，原样转发。
                return null;
            }
            args[INDEX] = ClientCore.getInstance().getHostPackageName();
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
