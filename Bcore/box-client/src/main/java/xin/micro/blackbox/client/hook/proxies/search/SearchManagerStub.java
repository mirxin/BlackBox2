package xin.micro.blackbox.client.hook.proxies.search;

import android.content.ComponentName;
import android.content.Context;
import android.os.IInterface;

import java.lang.reflect.Method;

import mirror.android.app.ISearchManager;
import mirror.android.content.pm.IPackageManager;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.StaticMethodHook;
import xin.micro.blackbox.client.managers.BPackageManager;

/**
 * Search manager ({@code ISearchManager}).
 *
 * <p>Ported from VirtualBox {@code search/SearchManagerStub}. VirtualBox hides an app's searchable
 * info by returning null when the <b>un-hooked</b> package manager knows the component. BlackBox did
 * not expose such a handle; {@link #realPackageManager()} now does. It asks
 * {@code ServiceManager} for the real {@code IPackageManager} every time, which is exactly the
 * un-hooked package manager because nothing replaces that service any more (the package hooks
 * moved to native binder interception, which never rewrites {@code sCache}). When the reflective
 * lookup is unavailable the original result is returned, so behaviour degrades to the previous
 * (un-hooked) state.</p>
 */
public class SearchManagerStub extends BinderInvocationStub {

    public SearchManagerStub() {
        super(ServiceManager.getService.call(Context.SEARCH_SERVICE));
    }

    @Override
    protected Object getWho() {
        return ISearchManager.Stub.asInterface.call(ServiceManager.getService.call(Context.SEARCH_SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.SEARCH_SERVICE);
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new StaticMethodHook("launchLegacyAssist"));
        addMethodHook(new StaticMethodHook("getSearchableInfo") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                if (args != null && args.length > 0 && args[0] instanceof ComponentName
                        && realComponentExists((ComponentName) args[0])) {
                    // VirtualBox: a real (non-virtual) activity's searchable info is hidden.
                    return null;
                }
                return super.hook(who, method, args);
            }
        });
    }

    private static boolean realComponentExists(ComponentName component) {
        if (component == null || component.getPackageName() == null) {
            return false;
        }
        // 「虚拟包里的组件」直接判为「真实 PMS 不认识」。
        //
        // 这句不能省：以前这里用的是注入前抓到的原始 IPackageManager（未被 hook），
        // 拿虚拟包名去查必然是 null。现在 PM 的整套 hook 已经迁到 native binder 拦截
        // （proxies/pm/PackageManagerStub），这次嵌套 getActivityInfo 会和普通调用一样被
        // ComponentInfoHook 接住、返回 BPackageManager 里的虚拟组件，答案就反了 ——
        // 虚拟应用自己的 searchable info 会被误藏。用 BPackageManager 判定能精确还原
        // 原来的答案，且不用依赖「谁没被 hook」这种脆弱前提。
        if (BPackageManager.get().isInstalled(component.getPackageName(), BClient.getUserId())) {
            return false;
        }
        IInterface pm = realPackageManager();
        if (pm == null) {
            return false;
        }
        try {
            Method m;
            try {
                m = pm.getClass().getMethod("getActivityInfo", ComponentName.class, long.class, int.class);
                return m.invoke(pm, component, 0L, BClient.getUserId()) != null;
            } catch (NoSuchMethodException e) {
                m = pm.getClass().getMethod("getActivityInfo", ComponentName.class, int.class, int.class);
                return m.invoke(pm, component, 0, BClient.getUserId()) != null;
            }
        } catch (Throwable t) {
            return false;
        }
    }

    /** 真实的 {@code IPackageManager}（{@code $Stub$Proxy}）；不可用时返回 {@code null}。 */
    private static IInterface realPackageManager() {
        try {
            // "package" 是 ServiceManager 里的服务名（Context.PACKAGE_SERVICE 是 @hide）。
            android.os.IBinder binder = ServiceManager.getService.call("package");
            return binder == null ? null : IPackageManager.Stub.asInterface.call(binder);
        } catch (Throwable t) {
            return null;
        }
    }
}
