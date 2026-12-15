package xin.micro.blackbox.client.hook.proxies.media.router;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * Media router service ({@code media_router})，走 native binder 拦截。
 *
 * <p>Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.media.router.MediaRouterServiceStub}. The first installed
 * package argument is rewritten for {@code registerClientAsUser} and {@code registerRouter2}.</p>
 */
public final class MediaRouterServiceStub {
    private static final String TAG = "MediaRouterServiceStub";
    /** AIDL 的 {@code DESCRIPTOR}。 */
    private static final String DESCRIPTOR = "android.media.IMediaRouterService";
    /** ServiceManager 里的名字（{@code Context.MEDIA_ROUTER_SERVICE}）。 */
    private static final String SERVICE = "media_router";

    private MediaRouterServiceStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; media router hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("registerClientAsUser", new ReplaceCallingPkgHook("registerClientAsUser"));
            // Ported from the upstream snapshot's IMediaRouterServiceProxy.
            hooks.put("registerRouter2", new ReplaceCallingPkgHook("registerRouter2"));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register media router hooks", t);
        }
    }

    /** 换第一个装着的包名后问真实服务；方法均为 void，因此恒认领。 */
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
