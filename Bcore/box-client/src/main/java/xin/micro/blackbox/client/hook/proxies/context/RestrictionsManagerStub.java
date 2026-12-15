package xin.micro.blackbox.client.hook.proxies.context;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * Restrictions service ({@code restrictions})，走 native binder 拦截。
 *
 * <p>Rewrites the calling package (first installed package argument) for restriction queries and
 * permission-response notifications, then asks the real service.</p>
 */
public final class RestrictionsManagerStub {
    private static final String TAG = "RestrictionsManagerStub";
    /** AIDL 的 {@code DESCRIPTOR}。 */
    private static final String DESCRIPTOR = "android.content.IRestrictionsManager";
    /** ServiceManager 里的名字（{@code Context.RESTRICTIONS_SERVICE}）。 */
    private static final String SERVICE = "restrictions";

    private RestrictionsManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; restrictions hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("getApplicationRestrictions",
                    new ReplaceCallingPkgHook("getApplicationRestrictions"));
            hooks.put("notifyPermissionResponse",
                    new ReplaceCallingPkgHook("notifyPermissionResponse"));
            hooks.put("requestPermission", new ReplaceCallingPkgHook("requestPermission"));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register restrictions hooks", t);
        }
    }

    private static Object callReal(String method, Object[] args) {
        try {
            return NativeCalls.call(SERVICE, method, args);
        } catch (RuntimeException e) {
            throw e;
        } catch (Error e) {
            throw e;
        } catch (Throwable t) {
            throw new RuntimeException(t);
        }
    }

    /**
     * 把第一个「装着的」包名参数换成宿主包名后问真实服务。
     *
     * <p>旧实现（{@code ReplaceCallingPkgMethodHook}）不论是否发生改写都会调真实服务；这里保持
     * 一致并始终认领（{@code returnsNullResult} 为 true，避免返回 null 时被 native 判成
     * 「不拦截」而转发原始参数）。</p>
     */
    static final class ReplaceCallingPkgHook extends BinderMethodHook {
        private final String method;

        ReplaceCallingPkgHook(String method) {
            this.method = method;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceFirstAppPkg(args);
            return callReal(method, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
