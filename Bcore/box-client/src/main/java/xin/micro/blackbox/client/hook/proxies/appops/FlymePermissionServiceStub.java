package xin.micro.blackbox.client.hook.proxies.appops;

import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ReplaceCallingPkgMethodHook;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.appops.FlymePermissionServiceStub}.
 *
 * <p>Meizu Flyme permission service ({@code flyme_permission}). Rewrites the calling package for
 * {@code noteIntentOperation}. Registered only when the mirror resolves on the device.</p>
 */
public class FlymePermissionServiceStub extends BinderInvocationStub {

    private static final String SERVICE = "flyme_permission";

    public FlymePermissionServiceStub() {
        super(ServiceManager.getService.call(SERVICE));
    }

    @Override
    protected Object getWho() {
        if (mirror.oem.IFlymePermissionService.Stub.asInterface == null) {
            return null;
        }
        return mirror.oem.IFlymePermissionService.Stub.asInterface.call(
                ServiceManager.getService.call(SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(SERVICE);
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new ReplaceCallingPkgMethodHook("noteIntentOperation"));
    }
}
