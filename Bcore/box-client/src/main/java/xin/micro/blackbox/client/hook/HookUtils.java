package xin.micro.blackbox.client.hook;

import android.content.ComponentName;
import android.os.IBinder;
import android.util.Log;

import java.lang.reflect.Method;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.managers.BPackageManager;

/**
 * Hook 登记 / 参数解析时共用的小工具。
 */
public final class HookUtils {
    private HookUtils() {
    }

    /**
     * 按名字在接口上找方法（取第一个同名方法）。
     *
     * <p><b>不要用 {@code interfaceClass.getMethod(name)}</b>：它其实是
     * {@code getMethod(String, Class<?>...)}，省略变参表示「零参数方法」，而这里的方法全都有
     * 参数 —— 会抛 {@code NoSuchMethodException}，所有 hook 静默不登记（真实踩过）。</p>
     */
    public static Method findMethod(Class<?> type, String name) {
        for (Method method : type.getMethods()) {
            if (method.getName().equals(name)) {
                return method;
            }
        }
        return null;
    }

    /**
     * 参数里的 {@code packageName} 是否是虚拟环境里的应用（真实 PMS 不认识它）。
     */
    public static boolean isVirtualPackage(String packageName) {
        return packageName != null
                && BPackageManager.get().isInstalled(packageName, BClient.getUserId());
    }

    /**
     * 参数里第一个 {@link ComponentName}；没有返回 null。
     */
    public static ComponentName firstComponent(Object[] args) {
        if (args == null) {
            return null;
        }
        for (Object arg : args) {
            if (arg instanceof ComponentName) {
                return (ComponentName) arg;
            }
        }
        return null;
    }

    /**
     * 参数里最后一个 String；没有返回 null。
     */
    public static String lastString(Object[] args) {
        if (args == null) {
            return null;
        }
        for (int i = args.length - 1; i >= 0; i--) {
            if (args[i] instanceof String) {
                return (String) args[i];
            }
        }
        return null;
    }

    /**
     * 用真实 binder 的 {@code getInterfaceDescriptor()} 解析 vendor / @hide 接口描述符；
     * 服务不在（非对应 ROM）或取不到时退回 {@code fallback}。
     */
    public static String resolveDescriptor(String tag, String service, String fallback) {
        try {
            final IBinder binder = NativeCalls.binderOf(service);
            if (binder != null) {
                final String descriptor = binder.getInterfaceDescriptor();
                if (descriptor != null && !descriptor.isEmpty()) {
                    return descriptor;
                }
            }
        } catch (Throwable t) {
            Log.w(tag, "cannot resolve " + service + " descriptor", t);
        }
        return fallback;
    }
}
