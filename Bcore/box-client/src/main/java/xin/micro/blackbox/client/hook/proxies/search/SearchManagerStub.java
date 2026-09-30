package xin.micro.blackbox.client.hook.proxies.search;

import android.content.ComponentName;
import android.content.Context;
import android.os.IInterface;

import java.lang.reflect.Method;

import mirror.android.app.ISearchManager;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.StaticMethodHook;
import xin.micro.blackbox.client.hook.proxies.pm.LitePackageManagerStub;

/**
 * Search manager ({@code ISearchManager}).
 *
 * <p>Ported from VirtualBox {@code search/SearchManagerStub}. VirtualBox hides an app's searchable
 * info by returning null when the <b>un-hooked</b> package manager knows the component. BlackBox did
 * not expose such a handle; {@link LitePackageManagerStub#getOriginalPackageManager()} now does
 * (captured before the PM is replaced). When the reflective lookup is unavailable the original
 * result is returned, so behaviour degrades to the previous (un-hooked) state.</p>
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
    public boolean isBadEnv() {
        return false;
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
        IInterface pm = LitePackageManagerStub.getOriginalPackageManager();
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
}
