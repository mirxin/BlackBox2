package xin.micro.blackbox.client.hook.proxies.search;

import android.content.ComponentName;
import android.content.Context;
import android.os.IBinder;
import android.util.Log;

import java.lang.reflect.Method;
import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.managers.BPackageManager;

/**
 * 搜索服务（{@code ISearchManager}），走 native binder 拦截。
 *
 * <p>Ported from VirtualBox {@code search/SearchManagerStub}：VirtualBox 对「真实组件」的
 * searchable info 返回 null（隐藏）。BlackBox 以前靠「注入前抓到的原始 IPackageManager
 * 快照」判「真实 PMS 认不认识这个组件」。</p>
 *
 * <h3>为什么不能改回快照式判断（AGENTS_MEMORY §4.10 / §5.1）</h3>
 *
 * <p>{@code IPackageManager} 的整套 hook 已经迁到 native binder 拦截
 * （{@code proxies/pm/PackageManagerStub}）。这里再发一次嵌套 {@code getActivityInfo}，会被
 * {@code ComponentInfoHook} 接住并返回<b>虚拟组件</b> —— 用「真实 PMS 认不认识」当判据的话，
 * 答案会整个反掉（虚拟应用自己的 searchable info 被误藏）。
 * 所以先用 {@link BPackageManager#isInstalled} 判虚拟包并直接返回 false，再去问真实 PMS。
 * <b>不要</b>把它改回快照式判断。</p>
 *
 * <h3>相对旧实现改名的方法（AOSP 16 AIDL 为准）</h3>
 *
 * <p>{@code launchLegacyAssist} 在
 * {@code frameworks/base/core/java/android/app/ISearchManager.aidl} 里<b>已不存在</b>：
 * Android 8 起该接口只有 {@code launchAssist(int userHandle, in Bundle args)}。旧 hook 只是
 * 「无操作转发」（{@code StaticMethodHook}），改名为 {@code launchAssist} 后语义不变
 * （改写 callingPackage 无关 —— 它没有包名参数）。</p>
 */
public final class SearchManagerStub {
    private static final String TAG = "SearchManagerStub";

    /**
     * AIDL 的 {@code DESCRIPTOR}，逐字抄自 ISearchManager.aidl。
     */
    private static final String DESCRIPTOR = "android.app.ISearchManager";

    /**
     * {@code ServiceManager} 里的名字。
     */
    private static final String SERVICE = Context.SEARCH_SERVICE;

    private SearchManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; search hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("launchAssist", new ForwardHook("launchAssist"));
            hooks.put("getSearchableInfo", new GetSearchableInfoHook());

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // 注册期异常在 HookManager.init() 的早期路径上，抛出去会打断后面所有服务。
            Log.e(TAG, "unable to register search hooks", t);
        }
    }

    private static boolean realComponentExists(ComponentName component) {
        if (component == null || component.getPackageName() == null) {
            return false;
        }
        // 「虚拟包里的组件」直接判为「真实 PMS 不认识」。这句不能省，理由见类注释与
        // AGENTS_MEMORY §4.10 的 SearchManagerStub 条目。
        if (BPackageManager.get().isInstalled(component.getPackageName(), BClient.getUserId())) {
            return false;
        }
        final Object pm = realPackageManager();
        if (pm == null) {
            return false;
        }
        try {
            Method m;
            try {
                m = pm.getClass().getMethod("getActivityInfo", ComponentName.class, long.class,
                        int.class);
                return m.invoke(pm, component, 0L, BClient.getUserId()) != null;
            } catch (NoSuchMethodException e) {
                m = pm.getClass().getMethod("getActivityInfo", ComponentName.class, int.class,
                        int.class);
                return m.invoke(pm, component, 0, BClient.getUserId()) != null;
            }
        } catch (Throwable t) {
            return false;
        }
    }

    /**
     * 真实的 {@code IPackageManager}（{@code $Stub$Proxy}）；不可用时返回 {@code null}。
     */
    private static Object realPackageManager() {
        try {
            // "package" 是 ServiceManager 里的服务名（Context.PACKAGE_SERVICE 是 @hide）。
            final IBinder binder = NativeCalls.binderOf("package");
            if (binder == null) {
                return null;
            }
            final Method asInterface = Class.forName("android.content.pm.IPackageManager$Stub")
                    .getMethod("asInterface", IBinder.class);
            return asInterface.invoke(null, binder);
        } catch (Throwable t) {
            Log.w(TAG, "unable to resolve the real IPackageManager", t);
            return null;
        }
    }

    /**
     * 纯转发（旧 {@code StaticMethodHook} 的等价物）。
     */
    static final class ForwardHook extends BinderMethodHook {

        private final String methodName;

        ForwardHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            return NativeCalls.callQuietly(SERVICE, methodName, args);
        }

        /**
         * {@code launchAssist} 返回 void：真实调用成功时的 null 也算「已处理」（§6.1）。
         */
        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /**
     * {@code getSearchableInfo(in ComponentName launchActivity)}。
     */
    static final class GetSearchableInfoHook extends BinderMethodHook {
        private static final String METHOD = "getSearchableInfo";

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof ComponentName
                    && realComponentExists((ComponentName) args[0])) {
                // VirtualBox：真实（非虚拟）activity 的 searchable info 被隐藏。
                return null;
            }
            return NativeCalls.callQuietly(SERVICE, METHOD, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
