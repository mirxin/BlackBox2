package xin.micro.blackbox.client.hook.proxies.permission;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * URI-grants service ({@code uri_grants})，走 native binder 拦截。
 *
 * <p>Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.permission.UriGrantsManagerStub}.</p>
 *
 * <p>旧实现除了往 {@code ServiceManager.sCache} 塞 proxy，还要把 {@code
 * android.app.UriGrantsManager.IUriGrantsManagerSingleton} 的 {@code mInstance} 换成 proxy ——
 * 那是 java 单例字段写入，native 拦截下不再需要：{@code UriGrantsManager.getService()} 拿到
 * 真实 binder 后，调用的 transact 依然会在本进程被拦截。</p>
 */
public final class UriGrantsManagerStub {
    private static final String TAG = "UriGrantsManagerStub";
    /** AIDL 的 {@code DESCRIPTOR}。 */
    private static final String DESCRIPTOR = "android.app.IUriGrantsManager";
    /** ServiceManager 里的名字（{@code Context.URI_GRANTS_SERVICE}）。 */
    private static final String SERVICE = "uri_grants";

    private UriGrantsManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; uri_grants hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("getUriPermissions", new ReplaceCallingPkgHook("getUriPermissions"));
            // void：旧实现直接吞掉（ResultStaticMethodHook(name, null)）。
            hooks.put("takePersistableUriPermission", new ConstantHook(null, true));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register uri_grants hooks", t);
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

    /** 换第一个装着的包名后问真实服务（旧实现为 ReplaceCallingPkgMethodHook）。 */
    static final class ReplaceCallingPkgHook extends BinderMethodHook {
        private final String method;

        ReplaceCallingPkgHook(String method) {
            this.method = method;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceFirstAppPkg(args);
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

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
