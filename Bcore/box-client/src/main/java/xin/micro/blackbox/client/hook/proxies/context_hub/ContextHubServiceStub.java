package xin.micro.blackbox.client.hook.proxies.context_hub;

import mirror.android.hardware.location.IContextHubService;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ResultStaticMethodHook;
import xin.micro.blackbox.utils.compat.BuildCompat;

/**
 * Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.context_hub.ContextHubServiceStub}.
 *
 * <p>Stubs out the context hub (low-power sensor hub) service for vapps.</p>
 */
public class ContextHubServiceStub extends BinderInvocationStub {

    public ContextHubServiceStub() {
        super(ServiceManager.getService.call(getServiceName()));
    }

    private static String getServiceName() {
        return BuildCompat.isOreo() ? "contexthub" : "contexthub_service";
    }

    @Override
    protected Object getWho() {
        return IContextHubService.Stub.asInterface.call(
                ServiceManager.getService.call(getServiceName()));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(getServiceName());
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new ResultStaticMethodHook("registerCallback", 0));
        addMethodHook(new ResultStaticMethodHook("getContextHubInfo", null));
        addMethodHook(new ResultStaticMethodHook("getContextHubHandles", new int[]{}));
    }
}
