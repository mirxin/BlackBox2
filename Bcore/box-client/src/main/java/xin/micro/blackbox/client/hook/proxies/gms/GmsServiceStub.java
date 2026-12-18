package xin.micro.blackbox.client.hook.proxies.gms;

import android.os.IBinder;
import android.util.Log;

import java.lang.reflect.Field;
import java.util.HashMap;
import java.util.Map;

import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * Google Play services 的 broker 服务（{@code "gms"}），走 native binder 拦截。
 *
 * <p>Ported from the upstream snapshot's {@code service/GmsProxy}。Google Play services 把 broker
 * 暴露成名为 {@code "gms"} 的 binder 服务。BlackBox 以前对 GMS 毫无处理，依赖 Google 的应用会在
 * {@code GetServiceRequest} 里看到宿主的包名 / uid，拿不到服务。这里把请求里的
 * {@code packageName}（以及任何「已安装的虚拟包」字符串参数）改写成宿主包名。</p>
 *
 * <h3>描述符为什么在运行期取（契约 §7.5）</h3>
 *
 * <p>broker 接口类 {@code com.google.android.gms.common.internal.IGmsServiceBroker} 在 GMS
 * <b>自己的 classloader</b> 里，{@code Class.forName} 常常找不到（也绝不能写死一个可能在任意 GMS
 * 版本上变的名字）。所以用 {@code ServiceManager.getService("gms").getInterfaceDescriptor()} 在
 * <b>运行期</b>拿描述符，再按描述符登记；拿不到就 {@code Log.w} 跳过，不抛。</p>
 *
 * <p>{@code NativeCalls.interfaceOf(descriptor)} 在这一步同样可能返回 null —— broker 接口类不在
 * boot classpath 上。那时的退化行为是「GMS 请求带宿主包名之外的东西落到真实 broker」，
 * 与不装 hook 时一致。</p>
 */
public final class GmsServiceStub {
    private static final String TAG = "GmsServiceStub";

    private static final String SERVICE = "gms";

    /**
     * 方法名：16 的 broker 通常只有一个 {@code getService}。
     */
    private static final String METHOD_GET_SERVICE = "getService";

    private GmsServiceStub() {
    }

    public static void register() {
        final String descriptor = brokerDescriptor();
        if (descriptor == null) {
            Log.w(TAG, "no gms binder / no interface descriptor; gms hooks stay un-installed");
            return;
        }
        final Class<?> interfaceClass = NativeCalls.interfaceOf(descriptor);
        if (interfaceClass == null) {
            // broker 接口在 GMS 自己的 classloader 里，boot classpath 上找不到是正常的。
            Log.w(TAG, "cannot resolve " + descriptor + "; gms hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put(METHOD_GET_SERVICE, new GetServiceHook());

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(descriptor, interfaceClass, hooks));
        } catch (Throwable t) {
            // 注册期异常在 HookManager.init() 的早期路径上，抛出去会打断后面所有服务。
            Log.e(TAG, "unable to register gms hooks", t);
        }
    }

    /**
     * 运行期取 broker 的接口描述符；拿不到返回 {@code null}（调用方跳过登记）。
     */
    private static String brokerDescriptor() {
        try {
            final IBinder binder = ServiceManager.getService.call(SERVICE);
            if (binder == null) {
                return null;
            }
            final String descriptor = binder.getInterfaceDescriptor();
            return descriptor == null || descriptor.isEmpty() ? null : descriptor;
        } catch (Throwable t) {
            Log.w(TAG, "unable to read the gms interface descriptor", t);
            return null;
        }
    }

    /**
     * Best-effort rewrite of {@code GetServiceRequest.packageName}.
     */
    private static void setPackageName(Object request) {
        try {
            final Field field = request.getClass().getDeclaredField("packageName");
            field.setAccessible(true);
            field.set(request, ClientCore.getInstance().getHostPackageName());
        } catch (Throwable ignored) {
            // 字段名逐 GMS 版本不同 —— 上面的字符串改写仍然生效。
        }
    }

    /**
     * {@code getService(...)}：先把「已安装的虚拟包」字符串全部换成宿主包名，
     * 再改写 {@code GetServiceRequest.packageName} 字段，最后问真实 broker。
     *
     * <p>两步都需要：字符串改写覆盖 broker 直接读的包名参数，
     * 字段改写覆盖被序列化进 {@code GetServiceRequest} 的那一份（那是 GMS 自己的
     * Parcelable，AIDL 参数表里只有 {@code Object} 形式，拿不到字段就无法在编码前改）。</p>
     */
    static final class GetServiceHook extends BinderMethodHook {

        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceAllAppPkg(args);
            if (args != null) {
                for (Object arg : args) {
                    if (arg != null && arg.getClass().getName().contains("GetServiceRequest")) {
                        setPackageName(arg);
                    }
                }
            }
            return NativeCalls.callQuietly(SERVICE, METHOD_GET_SERVICE, args);
        }

        /**
         * GMS 的 {@code getService} 常见实现是 {@code void}（结果走 {@code IGmsServiceBroker}
         * 的 callback），真实调用返回 null 时必须仍算「已处理」，否则会带着原参数转发（§6.1）。
         */
        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
