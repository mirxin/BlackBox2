package xin.micro.blackbox.client.hook.proxies.battery_stats;

import android.content.Context;
import android.os.IInterface;
import android.os.health.SystemHealthManager;

import java.lang.reflect.Method;

import mirror.android.os.ServiceManager;
import mirror.com.android.internal.app.IBatteryStats;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ReplaceLastUidMethodHook;
import xin.micro.blackbox.share.process.ProcessCore;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.battery_stats.BatteryStatsHub}.
 *
 * <p>Battery-stats service. {@code takeUidSnapshot} needs the BATTERY_STATS permission, so a vapp
 * would get a {@link SecurityException}; the hook rewrites the uid and returns {@code null}
 * instead of crashing.</p>
 */
public class BatteryStatsHub extends BinderInvocationStub {

    private static final String SERVICE_NAME = "batterystats";

    public BatteryStatsHub() {
        super(ServiceManager.getService.call(SERVICE_NAME));
    }

    @Override
    protected Object getWho() {
        return IBatteryStats.Stub.asInterface.call(ServiceManager.getService.call(SERVICE_NAME));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(SERVICE_NAME);
        if (mirror.android.os.health.SystemHealthManager.mBatteryStats != null) {
            SystemHealthManager manager = (SystemHealthManager)
                    ProcessCore.getInstance().getContext().getSystemService(Context.SYSTEM_HEALTH_SERVICE);
            try {
                mirror.android.os.health.SystemHealthManager.mBatteryStats.set(manager, (IInterface) proxyInvocation);
            } catch (Throwable e) {
                // ignore
            }
        }
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        // android.permission.BATTERY_STATS needs a system app
        addMethodHook(new ReplaceLastUidMethodHook("takeUidSnapshot") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                try {
                    return super.hook(who, method, args);
                } catch (Throwable e) {
                    return null;
                }
            }
        });
    }
}
