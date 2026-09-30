package xin.micro.blackbox.client.hook.proxies.isub;

import java.lang.reflect.Method;

import mirror.android.os.ServiceManager;
import mirror.com.android.internal.telephony.ISub;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ReplaceCallingPkgMethodHook;
import xin.micro.blackbox.client.hook.base.ReplaceLastPkgMethodHook;
import xin.micro.blackbox.client.hook.base.StaticMethodHook;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.isub.ISubStub}.
 *
 * <p>Subscription-info service. Rewrites the calling package so a vapp only sees subscriptions
 * bound to the host package instead of leaking another app's SIM data.</p>
 */
public class ISubStub extends BinderInvocationStub {

    private static final String SERVICE = "isub";

    public ISubStub() {
        super(ServiceManager.getService.call(SERVICE));
    }

    @Override
    protected Object getWho() {
        return ISub.Stub.asInterface.call(ServiceManager.getService.call(SERVICE));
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
        addMethodHook(new ReplaceCallingPkgMethodHook("getAllSubInfoList"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getAllSubInfoCount"));
        addMethodHook(new ReplaceLastPkgMethodHook("getActiveSubscriptionInfo"));
        addMethodHook(new ReplaceLastPkgMethodHook("getActiveSubscriptionInfoForIccId"));
        addMethodHook(new ReplaceLastPkgMethodHook("getActiveSubscriptionInfoForSimSlotIndex"));
        addMethodHook(new StaticMethodHook("getActiveSubscriptionInfoList") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                try {
                    return super.hook(who, method, args);
                } catch (Throwable e) {
                    return null;
                }
            }
        });
        addMethodHook(new ReplaceLastPkgMethodHook("getActiveSubInfoCount"));
        addMethodHook(new ReplaceLastPkgMethodHook("getSubscriptionProperty"));
    }
}
