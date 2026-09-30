package xin.micro.blackbox.client.hook.proxies.permission;

import android.os.IBinder;
import android.os.IInterface;

import mirror.android.app.UriGrantsManager;
import mirror.android.util.Singleton;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ReplaceCallingPkgMethodHook;
import xin.micro.blackbox.client.hook.base.ResultStaticMethodHook;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.permission.UriGrantsManagerStub}.
 *
 * <p>The URI-grants service is not registered in {@code ServiceManager}; it is a lazily created
 * {@code android.util.Singleton} cached on {@code android.app.UriGrantsManager}. The stub replaces
 * both the singleton instance and the {@code uri_grants} service entry.</p>
 */
public class UriGrantsManagerStub extends BinderInvocationStub {

    private static final String SERVICE = "uri_grants";

    public UriGrantsManagerStub() {
        super(asBinder(getServiceInterface()));
    }

    private static IInterface getServiceInterface() {
        if (UriGrantsManager.getService == null) {
            return null;
        }
        try {
            return UriGrantsManager.getService.call();
        } catch (Throwable e) {
            return null;
        }
    }

    private static IBinder asBinder(IInterface iInterface) {
        return iInterface != null ? iInterface.asBinder() : null;
    }

    @Override
    protected Object getWho() {
        return getServiceInterface();
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        if (UriGrantsManager.IUriGrantsManagerSingleton != null && Singleton.mInstance != null) {
            Object singleton = UriGrantsManager.IUriGrantsManagerSingleton.get();
            if (singleton != null) {
                Singleton.mInstance.set(singleton, proxyInvocation);
            }
        }
        replaceSystemService(SERVICE);
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new ReplaceCallingPkgMethodHook("getUriPermissions"));
        addMethodHook(new ResultStaticMethodHook("takePersistableUriPermission", null));
    }
}
