package xin.micro.blackbox.client.hook.proxies.app;

import android.util.Log;

import java.lang.reflect.Method;
import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.share.process.ProcessCore;

/**
 * Android 13+ 的 per-app locale（{@link android.app.LocaleManager}）hook，走 native binder 拦截。
 *
 * <h3>为什么需要它</h3>
 * <p>{@code LocaleManagerService} 用</p>
 * <pre>
 *     callingUid == getPackageUid(packageName)
 * </pre>
 * <p>来判断调用者是否在操作「自己」。访客在 BlackBox 里跑在宿主 uid 下，而
 * {@code LocaleManager} 传出去的却是访客自己的包名（如 tv.danmaku.bili），两者对不上，
 * 系统就要求 {@code CHANGE_CONFIGURATION} 权限：</p>
 * <pre>
 *     SecurityException: setApplicationLocales: Neither user 10205 nor current
 *     process has android.permission.CHANGE_CONFIGURATION.
 * </pre>
 * <p>这个异常发生在 bilibili {@code Localization.&lt;clinit&gt;} 里，会把类初始化搞挂，
 * 后续所有 {@code Localization} 引用都变成 {@code NoClassDefFoundError} 并闪退。</p>
 *
 * <p>处理方式和 {@code SettingsProviderStub} / {@code RestrictionsManagerStub} 一致：
 * 把包名参数改写成宿主包名，让 uid 校验通过。</p>
 *
 * <h3>与旧实现的差异</h3>
 * <p>旧实现是 {@code BinderInvocationStub}，靠 {@code java.lang.reflect.Proxy} 改
 * {@code args[0]} 后 {@code method.invoke}。native 拦截下改 {@code args} 不会影响转发
 * （转发用的是调用方的原始 {@code Parcel}），所以必须「改写 → 自己问真实服务 → 交回答案」，
 * 靠 {@code binder_hook.c} 的同接口重入闸门避免递归。同时不再写
 * {@code ServiceManager.sCache} 与任何系统单例字段。</p>
 */
public final class LocaleManagerStub {

    private static final String TAG = "LocaleManagerStub";

    /**
     * AIDL 的 {@code DESCRIPTOR}。
     *
     * <p>注意：{@code ILocaleManager.aidl} 不在 {@code /media/micro/WorkSpace/rec} 这棵裁剪过的
     * AOSP 树里（该目录下只有 core/apex 的一部分），所以全限定名以仓库内既有的
     * {@code mirror.android.app.ILocaleManager}（{@code RefClass.load(..., "android.app.ILocaleManager")}）
     * 为准 —— 那是真机上验证过的名字。</p>
     */
    private static final String DESCRIPTOR = "android.app.ILocaleManager";
    /** {@code Context.LOCALE_SERVICE}（API 33+）。 */
    private static final String SERVICE = "locale";

    private LocaleManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            // Android 13 之前没有这个接口；老 ROM 上跳过。
            Log.i(TAG, DESCRIPTOR + " is absent on this ROM, skip");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            put(hooks, interfaceClass, "setApplicationLocales");
            put(hooks, interfaceClass, "getApplicationLocales");

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register locale hooks", t);
        }
    }

    /** 只在接口确实声明了该方法时登记，避免把别的版本 / ROM 的方法名硬塞进来。 */
    private static void put(Map<String, BinderMethodHook> hooks, Class<?> interfaceClass,
                            String name) {
        final Method method = find(interfaceClass, name);
        if (method == null) {
            Log.i(TAG, DESCRIPTOR + " has no " + name + " on this ROM, skip");
            return;
        }
        hooks.put(name, new RewritePackageNameHook(name));
    }

    private static Method find(Class<?> interfaceClass, String name) {
        for (Method method : interfaceClass.getMethods()) {
            if (method.getName().equals(name)) {
                return method;
            }
        }
        return null;
    }

    /** 把 {@code args[0]}（包名）换成宿主包名，再问真实服务。 */
    static final class RewritePackageNameHook extends BinderMethodHook {

        private final String method;

        RewritePackageNameHook(String method) {
            this.method = method;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof String) {
                // 把 vapp 包名换成宿主包名，否则系统会认为调用者在操作别的应用。
                args[0] = ProcessCore.getInstance().getHostPackageName();
            }
            return NativeCalls.callQuietly(SERVICE, method, args);
        }

        @Override
        protected boolean returnsNullResult() {
            // 真实调用失败（callQuietly 吞成 null）时也必须截断：否则会被判成「不拦截」，
            // 把<b>未改写</b>的访客包名转发出去，又回到
            // SecurityException: CHANGE_CONFIGURATION 那条闪退老路。
            // getApplicationLocales 声明返回 LocaleList，null 是合法值（表示「没有 per-app
            // locale」），dispatch 会按声明类型写 presence=0。
            return true;
        }
    }
}
