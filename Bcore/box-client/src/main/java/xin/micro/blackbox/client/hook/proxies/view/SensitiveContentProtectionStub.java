package xin.micro.blackbox.client.hook.proxies.view;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.HookUtils;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * Android 14+ sensitive-content protection service（{@code
 * sensitive_content_protection_service}），走 native binder 拦截。
 *
 * <p>Ported from the upstream snapshot's {@code
 * service/ISensitiveContentProtectionManagerProxy}. The only entry point,
 * {@code setSensitiveContentProtection}, carries the requesting package; rewrite any installed
 * virtual package argument to the host package.</p>
 *
 * <p><b>描述符来源</b>：AOSP 16 里这个接口不在 {@code frameworks/base} 的 .aidl 树里（vendor 分区
 * 实现），所以运行期用 {@link NativeCalls#binderOf(String)} 取真实 binder 的
 * {@code getInterfaceDescriptor()}；拿不到时退回旧代码里 {@code $Stub} 类名对应的接口名
 * {@code android.view.ISensitiveContentProtectionManager}。</p>
 */
public final class SensitiveContentProtectionStub {
    private static final String TAG = "SensitiveContentProtectionStub";
    /**
     * 兜底描述符（旧代码用 {@code android.view.ISensitiveContentProtectionManager$Stub}）。
     */
    private static final String FALLBACK_DESCRIPTOR =
            "android.view.ISensitiveContentProtectionManager";
    /**
     * ServiceManager 里的名字。
     */
    private static final String SERVICE = "sensitive_content_protection_service";

    private SensitiveContentProtectionStub() {
    }

    public static void register() {
        final String descriptor = HookUtils.resolveDescriptor(TAG, SERVICE, FALLBACK_DESCRIPTOR);
        final Class<?> interfaceClass = NativeCalls.interfaceOf(descriptor);
        if (interfaceClass == null) {
            Log.w(TAG, descriptor + " unavailable; sensitive content hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("setSensitiveContentProtection", new SetHook());
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(descriptor, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register sensitive content hooks", t);
        }
    }

    static final class SetHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceAllAppPkg(args);
            return NativeCalls.callUnchecked(SERVICE, "setSensitiveContentProtection", args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
