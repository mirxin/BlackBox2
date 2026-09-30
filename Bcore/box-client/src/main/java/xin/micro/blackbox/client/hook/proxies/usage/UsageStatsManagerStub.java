package xin.micro.blackbox.client.hook.proxies.usage;

import android.content.Context;

import java.lang.reflect.Method;

import mirror.android.app.IUsageStatsManager;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ReplaceLastPkgMethodHook;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.usage.UsageStatsManagerStub}.
 *
 * <p>Scopes usage-stats queries to the host package so a vapp cannot query usage of other apps, and
 * rewrites temporarily whitelisted packages.</p>
 *
 * <p>Note: VirtualBox additionally routes {@code setAppInactive}/{@code isAppInactive} through its
 * activity manager. BlackBox's {@code BActivityManager} has no equivalent state, so those two stay
 * un-hooked.</p>
 */
public class UsageStatsManagerStub extends BinderInvocationStub {

    public UsageStatsManagerStub() {
        super(ServiceManager.getService.call(Context.USAGE_STATS_SERVICE));
    }

    @Override
    protected Object getWho() {
        return IUsageStatsManager.Stub.asInterface.call(
                ServiceManager.getService.call(Context.USAGE_STATS_SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.USAGE_STATS_SERVICE);
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new ReplaceLastPkgMethodHook("queryUsageStats"));
        addMethodHook(new ReplaceLastPkgMethodHook("queryConfigurations"));
        addMethodHook(new ReplaceLastPkgMethodHook("queryEvents"));
        addMethodHook(new ReplacePkgAndUserIdMethodHook("whitelistAppTemporarily"));
    }

    private static class ReplacePkgAndUserIdMethodHook extends ReplaceLastPkgMethodHook {
        ReplacePkgAndUserIdMethodHook(String name) {
            super(name);
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (args != null && args.length > 0 && args[args.length - 1] instanceof Integer) {
                args[args.length - 1] = 0;
            }
            return super.hook(who, method, args);
        }
    }
}
