package xin.micro.blackbox.client.hook.proxies.view;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * Graphics-stats service ({@code graphicsstats})，走 native binder 拦截。
 *
 * <p>{@code requestBufferForProcess(String packageName, IGraphicsStatsCallback)}：把第一个包名参数
 * 换成宿主包名后问真实服务。</p>
 */
public final class GraphicsStatsStub {
    private static final String TAG = "GraphicsStatsStub";
    /** AIDL 的 {@code DESCRIPTOR}。 */
    private static final String DESCRIPTOR = "android.view.IGraphicsStats";
    /** ServiceManager 里的名字。 */
    private static final String SERVICE = "graphicsstats";

    private GraphicsStatsStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; graphicsstats hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("requestBufferForProcess", new RequestBufferForProcessHook());
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register graphicsstats hooks", t);
        }
    }

    static final class RequestBufferForProcessHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceFirstAppPkg(args);
            try {
                return NativeCalls.call(SERVICE, "requestBufferForProcess", args);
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
