package xin.micro.blackbox.client.hook.proxies.telephony;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/**
 * Telephony registry ({@code ITelephonyRegistry})，走 native binder 拦截。
 *
 * <p>把参数里所有匹配虚拟包名的 String 替换成宿主包名，绕过 system_server 的 UID 校验，
 * 然后用改写后的参数再问一次真实服务（native 侧同接口重入闸门保证不递归）。</p>
 *
 * <p>旧代码里的 {@code listen} / {@code listenForSubscriber} 两个方法在 Android 16 的
 * {@code ITelephonyRegistry.aidl} 中已经不存在（被 {@code listenWithEventList} 取代）；
 * 按契约「hooks 的 key 必须是 AIDL 里真实存在的方法名」，这两个方法不再登记。</p>
 */
public final class TelephonyRegistryStub {
    private static final String TAG = "TelephonyRegistryStub";
    /**
     * AIDL 的 {@code DESCRIPTOR}。
     */
    private static final String DESCRIPTOR = "com.android.internal.telephony.ITelephonyRegistry";
    /**
     * ServiceManager 里的名字。
     */
    private static final String SERVICE = "telephony.registry";

    private TelephonyRegistryStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; telephony registry hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("listenWithEventList", new ReplacePkgHook("listenWithEventList"));
            hooks.put("addOnSubscriptionsChangedListener",
                    new ReplacePkgHook("addOnSubscriptionsChangedListener"));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register telephony registry hooks", t);
        }
    }

    /**
     * 把 args 里所有匹配虚拟包名的 String 替换成宿主包名，绕过 system_server 的 UID 校验。
     */
    static void replacePackageInArgs(Object[] args) {
        if (args == null) {
            return;
        }
        for (int i = 0; i < args.length; i++) {
            if (args[i] instanceof String) {
                String s = (String) args[i];
                if (isVirtualPackage(s)) {
                    args[i] = ClientCore.getInstance().getHostPackageName();
                }
            }
        }
    }

    static boolean isVirtualPackage(String s) {
        if (s == null) {
            return false;
        }
        return BClient.getVPackageName() != null && s.equals(BClient.getVPackageName());
    }

    /**
     * 改包名后问真实服务。这些方法都是 void，改写成功就必须认领，否则 native 会把原始参数
     * 再转发一遍（改写白做）。
     */
    static final class ReplacePkgHook extends BinderMethodHook {
        private final String methodName;
        private final ThreadLocal<Boolean> intercepted = new ThreadLocal<>();

        ReplacePkgHook(String methodName) {
            this.methodName = methodName;
        }

        private static boolean mentionsVirtualPackage(Object[] args) {
            for (Object arg : args) {
                if (arg instanceof String && isVirtualPackage((String) arg)) {
                    return true;
                }
            }
            return false;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            intercepted.remove();
            if (args == null || !mentionsVirtualPackage(args)) {
                // 没有虚拟包名可改：不认领，原样转发。
                return null;
            }
            replacePackageInArgs(args);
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
