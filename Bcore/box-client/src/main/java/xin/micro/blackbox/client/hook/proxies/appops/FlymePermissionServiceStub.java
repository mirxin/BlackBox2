package xin.micro.blackbox.client.hook.proxies.appops;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * 魅族 Flyme 权限服务（{@code flyme_permission}）的 hook。
 *
 * <p>入口只有一个 {@code noteIntentOperation}，语义与 appops 的 note 相同：包名参数是调用者
 * 身份，访客传自己的包名会被 {@code checkCallerIsSameApp} 拒。旧实现用
 * {@code ReplaceCallingPkgMethodHook}（即 {@code replaceFirstAppPkg}）解决，这里保持同样的
 * 改写策略，但必须「改写后自己问一次真实服务」—— native 转发用的是调用方的原始
 * {@code Parcel}，改 {@code args} 对转发无效。</p>
 *
 * <p>服务只在 Flyme 上存在，别的机器 {@code Class.forName} 直接失败，跳过即可。</p>
 */
public final class FlymePermissionServiceStub {

    private static final String TAG = "FlymePermissionServiceStub";

    private static final String SERVICE = "flyme_permission";
    /** 产生描述符的接口全限定名，见仓库内 {@code mirror.oem.IFlymePermissionService}。 */
    private static final String DESCRIPTOR = "meizu.security.IFlymePermissionService";

    private FlymePermissionServiceStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            // 非魅族 ROM：没有这个服务，正常跳过。
            Log.i(TAG, DESCRIPTOR + " is absent on this ROM, skip");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("noteIntentOperation", new ReplaceFirstPkgHook("noteIntentOperation"));

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register flyme_permission hooks", t);
        }
    }

    /** 把第一个装着的包名换成宿主包名，再问真实服务。 */
    static final class ReplaceFirstPkgHook extends BinderMethodHook {
        private final String method;

        ReplaceFirstPkgHook(String method) {
            this.method = method;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceFirstAppPkg(args);
            return NativeCalls.callQuietly(SERVICE, method, args);
        }

        @Override
        protected boolean returnsNullResult() {
            // noteIntentOperation 在 Flyme 的不同版本上返回 void 或 int。真实调用被
            // callQuietly 吞成 null 时不能退化成「转发访客身份参数」（那会直接抛
            // SecurityException 把访客进程打死），所以一律截断。
            return true;
        }
    }
}
