package xin.micro.blackbox.client.hook.proxies.media.router;

import android.content.Context;

import mirror.android.media.IMediaRouterService;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ReplaceCallingPkgMethodHook;

/**
 * Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.media.router.MediaRouterServiceStub}.
 *
 * <p>Media router service ({@code media_router}). BlackBox had no hook for it; the calling package
 * is rewritten for {@code registerClientAsUser}.</p>
 */
public class MediaRouterServiceStub extends BinderInvocationStub {

    public MediaRouterServiceStub() {
        super(ServiceManager.getService.call(Context.MEDIA_ROUTER_SERVICE));
    }

    @Override
    protected Object getWho() {
        return IMediaRouterService.Stub.asInterface.call(
                ServiceManager.getService.call(Context.MEDIA_ROUTER_SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.MEDIA_ROUTER_SERVICE);
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new ReplaceCallingPkgMethodHook("registerClientAsUser"));
        // Ported from the upstream snapshot's IMediaRouterServiceProxy.
        addMethodHook(new ReplaceCallingPkgMethodHook("registerRouter2"));
    }
}
