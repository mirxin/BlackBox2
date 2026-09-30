package xin.micro.blackbox.client.hook.proxies.permission;

import mirror.android.os.ServiceManager;
import mirror.android.permission.IPermissionManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ReplaceCallingPkgMethodHook;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.permission.PermissionManagerStub}.
 *
 * <p>Android 11+ permission manager. Rewrites the package for
 * {@code checkDeviceIdentifierAccess} so device-identifier access checks are attributed to the
 * host package rather than the vapp.</p>
 */
public class PermissionManagerStub extends BinderInvocationStub {

    private static final String SERVICE = "permissionmgr";

    public PermissionManagerStub() {
        super(ServiceManager.getService.call(SERVICE));
    }

    @Override
    protected Object getWho() {
        return IPermissionManager.Stub.asInterface.call(ServiceManager.getService.call(SERVICE));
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
        addMethodHook(new ReplaceCallingPkgMethodHook("checkDeviceIdentifierAccess"));
    }
}
