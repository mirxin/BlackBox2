package xin.micro.blackbox.client.hook.proxies.isub;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.isub.ISubStub}.
 *
 * <p>Subscription-info service. Rewrites the calling package so a vapp only sees subscriptions
 * bound to the host package instead of leaking another app's SIM data.</p>
 */
public final class ISubStub {
    private static final String TAG = "ISubStub";
    /** AIDL 的 {@code DESCRIPTOR}。 */
    private static final String DESCRIPTOR = "com.android.internal.telephony.ISub";
    /** ServiceManager 里的名字。 */
    private static final String SERVICE = "isub";

    private ISubStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; subscription hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("getAllSubInfoList", new ReplacePkgHook("getAllSubInfoList",
                    ReplacePkgHook.FIRST));
            hooks.put("getAllSubInfoCount", new ReplacePkgHook("getAllSubInfoCount",
                    ReplacePkgHook.FIRST));
            hooks.put("getActiveSubscriptionInfo", new ReplacePkgHook("getActiveSubscriptionInfo",
                    ReplacePkgHook.LAST));
            hooks.put("getActiveSubscriptionInfoForIccId",
                    new ReplacePkgHook("getActiveSubscriptionInfoForIccId", ReplacePkgHook.LAST));
            hooks.put("getActiveSubscriptionInfoForSimSlotIndex",
                    new ReplacePkgHook("getActiveSubscriptionInfoForSimSlotIndex",
                            ReplacePkgHook.LAST));
            // 旧实现是 StaticMethodHook("getActiveSubscriptionInfoList")：不改包名、只转发，
            // 异常时归 null。迁到 native 后改成「等价转发 + 异常吞掉返回 null」（见下），
            // 不额外引入包名改写（与旧行为保持一致）。
            hooks.put("getActiveSubscriptionInfoList",
                    new QuietForwardHook("getActiveSubscriptionInfoList"));
            hooks.put("getActiveSubInfoCount", new ReplacePkgHook("getActiveSubInfoCount",
                    ReplacePkgHook.LAST));
            hooks.put("getSubscriptionProperty", new ReplacePkgHook("getSubscriptionProperty",
                    ReplacePkgHook.LAST));

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register subscription hooks", t);
        }
    }

    /**
     * 改写包名后问真实服务。{@code FIRST} 对应旧 ReplaceCallingPkgMethodHook，{@code LAST}
     * 对应旧 ReplaceLastPkgMethodHook（对返回值是对象 / 数组 / List 的方法，null 也是合法答案，
     * 必须认领）。
     */
    static final class ReplacePkgHook extends BinderMethodHook {
        static final int FIRST = 1;
        static final int LAST = 2;

        private final String methodName;
        private final int mode;
        private final ThreadLocal<Boolean> intercepted = new ThreadLocal<>();

        ReplacePkgHook(String methodName, int mode) {
            this.methodName = methodName;
            this.mode = mode;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            intercepted.remove();
            final boolean rewritten = mode == FIRST
                    ? MethodParameterUtils.replaceFirstAppPkg(args) != null
                    : MethodParameterUtils.replaceLastAppPkg(args) != null;
            if (!rewritten) {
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

    /**
     * 只转发（不改参数），异常时归 null —— 与旧 {@code StaticMethodHook} 的 try/catch 完全等价。
     *
     * <p>不改参数时其实也可以不挂 hook 让 native 原样转发，但那样真实服务抛的异常会直接冒给
     * 访客；旧实现是吞掉并返回 null，保留该语义。</p>
     */
    static final class QuietForwardHook extends BinderMethodHook {
        private final String methodName;
        private final ThreadLocal<Boolean> intercepted = new ThreadLocal<>();

        QuietForwardHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            intercepted.remove();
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
