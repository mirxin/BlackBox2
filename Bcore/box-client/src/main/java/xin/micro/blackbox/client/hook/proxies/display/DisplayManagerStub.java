package xin.micro.blackbox.client.hook.proxies.display;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * 显示服务（{@code IDisplayManager}），走 native binder 拦截。
 *
 * <p>原实现是 {@code ClassInvocationStub}：先 {@code DisplayManagerGlobal.getInstance()}，
 * 再从 {@code mDm} 字段取出 {@code IDisplayManager} 并<b>把 Proxy 写回那个字段</b>。迁移后
 * 注入链整段消失（契约 §8.6：不再写系统单例字段），调用在
 * {@code IPCThreadState::transact} 上被拦下后就地处理。</p>
 *
 * <h3>唯一的 hook 语义</h3>
 *
 * <p>{@code createVirtualDisplay(int width, int height, int densityDpi,
 * VirtualDisplayConfig, IVirtualDisplayCallback, IMediaProjection, String packageName)}
 * 的最后一个参数是 callingPackage：访客传自己的包名、uid 却是宿主的，
 * {@code DisplayManagerService} 的 app-ops / 包名校验会失败。改写后<b>自己问一次真实服务</b>——
 * native 拦截不能「改参数后放行」（契约 §1）。</p>
 *
 * <p>改写用 {@link MethodParameterUtils#replaceFirstAppPkg(Object[])}：这个方法只有一个
 * String 参数，且它是最后一位，用「第一个已安装的包名」判据安全。</p>
 */
public final class DisplayManagerStub {
    private static final String TAG = "DisplayManagerStub";

    /**
     * AIDL 的 {@code DESCRIPTOR}，逐字抄自 IDisplayManager.aidl。
     */
    private static final String DESCRIPTOR = "android.hardware.display.IDisplayManager";

    /**
     * {@code ServiceManager} 里的名字。
     */
    private static final String SERVICE = "display";

    private DisplayManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; display hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("createVirtualDisplay", new CreateVirtualDisplayHook());

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // 注册期异常在 HookManager.init() 的早期路径上，抛出去会打断后面所有服务。
            Log.e(TAG, "unable to register display hooks", t);
        }
    }

    /**
     * {@code createVirtualDisplay(...)}：改写 callingPackage 后问真实服务。
     */
    static final class CreateVirtualDisplayHook extends BinderMethodHook {
        private static final String METHOD = "createVirtualDisplay";

        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceFirstAppPkg(args);
            return NativeCalls.callQuietly(SERVICE, METHOD, args);
        }

        /**
         * 16 的返回类型是 {@code int}（displayId），失败时是负值而不是 null；但真实调用抛异常时
         * {@code callQuietly} 返回 null，那时也要算「已处理」—— 否则会带着访客包名的原始参数
         * 转发出去，重新触发同一个 {@code SecurityException}（契约 §6.1）。
         */
        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
