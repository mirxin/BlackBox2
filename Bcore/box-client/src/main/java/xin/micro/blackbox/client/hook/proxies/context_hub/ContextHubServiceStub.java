package xin.micro.blackbox.client.hook.proxies.context_hub;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.utils.compat.BuildCompat;

/**
 * Context hub (low-power sensor hub) service，走 native binder 拦截。
 *
 * <p>Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.context_hub.ContextHubServiceStub}.</p>
 */
public final class ContextHubServiceStub {
    private static final String TAG = "ContextHubServiceStub";
    /** AIDL 的 {@code DESCRIPTOR}。 */
    private static final String DESCRIPTOR = "android.hardware.location.IContextHubService";

    private ContextHubServiceStub() {
    }

    /** service 名随版本变化：O 起是 {@code contexthub}，更早是 {@code contexthub_service}。 */
    private static String serviceName() {
        return BuildCompat.isOreo() ? "contexthub" : "contexthub_service";
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; contexthub hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("registerCallback", new ConstantHook(0));
            hooks.put("getContextHubInfo", new ConstantHook(null, true));
            hooks.put("getContextHubHandles", new ConstantHook(new int[]{}));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register contexthub hooks", t);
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
