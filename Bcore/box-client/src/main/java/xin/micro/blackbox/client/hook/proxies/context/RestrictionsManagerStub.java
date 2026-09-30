package xin.micro.blackbox.client.hook.proxies.context;

import android.content.Context;

import mirror.android.content.IRestrictionsManager;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ReplaceCallingPkgMethodHook;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.restriction.RestrictionStub} and
 * the original BlackBox stub.
 *
 * <p>Rewrites the calling package for restriction queries and permission-response notifications.</p>
 */
public class RestrictionsManagerStub extends BinderInvocationStub {

    public RestrictionsManagerStub() {
        super(ServiceManager.getService.call(Context.RESTRICTIONS_SERVICE));
    }

    @Override
    protected Object getWho() {
        return IRestrictionsManager.Stub.asInterface.call(ServiceManager.getService.call(Context.RESTRICTIONS_SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.RESTRICTIONS_SERVICE);
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new ReplaceCallingPkgMethodHook("getApplicationRestrictions"));
        addMethodHook(new ReplaceCallingPkgMethodHook("notifyPermissionResponse"));
        addMethodHook(new ReplaceCallingPkgMethodHook("requestPermission"));
    }
}
