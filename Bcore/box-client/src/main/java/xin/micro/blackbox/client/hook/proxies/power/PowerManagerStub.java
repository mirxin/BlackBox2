package xin.micro.blackbox.client.hook.proxies.power;

import android.content.Context;
import android.os.Build;
import android.os.WorkSource;

import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;

import mirror.android.os.IPowerManager;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ReplaceLastPkgMethodHook;
import xin.micro.blackbox.client.hook.base.ReplaceSequencePkgMethodHook;
import xin.micro.blackbox.client.hook.base.ResultStaticMethodHook;
import xin.micro.blackbox.client.hook.base.StaticMethodHook;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.power.PowerManagerStub}.
 *
 * <p>Rewrites the calling package/worksource and swallows the {@link SecurityException} that the
 * framework throws when a vapp tries to acquire a wake lock with a source it does not own.</p>
 */
public class PowerManagerStub extends BinderInvocationStub {

    public PowerManagerStub() {
        super(ServiceManager.getService.call(Context.POWER_SERVICE));
    }

    @Override
    protected Object getWho() {
        return IPowerManager.Stub.asInterface.call(ServiceManager.getService.call(Context.POWER_SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.POWER_SERVICE);
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new ReplaceLastPkgMethodHook("wakeUp"));
        addMethodHook(new ReplaceSequencePkgMethodHook("acquireWakeLock", 2) {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                replaceWorkSource(args);
                try {
                    return super.hook(who, method, args);
                } catch (InvocationTargetException e) {
                    return onHandleError(e);
                }
            }
        });
        addMethodHook(new ReplaceLastPkgMethodHook("acquireWakeLockWithUid") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                replaceWorkSource(args);
                try {
                    return super.hook(who, method, args);
                } catch (InvocationTargetException e) {
                    return onHandleError(e);
                }
            }
        });
        addMethodHook(new ResultStaticMethodHook("updateWakeLockWorkSource", 0) {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                replaceWorkSource(args);
                return super.hook(who, method, args);
            }
        });
        if (Build.MANUFACTURER.equalsIgnoreCase("FUJITSU")) {
            addMethodHook(new StaticMethodHook("acquireWakeLockWithLogging") {
                @Override
                protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                    if (args.length > 3 && args[3] instanceof String && isAppPkg((String) args[3])) {
                        args[3] = getHostPkg();
                    }
                    replaceWorkSource(args);
                    return super.hook(who, method, args);
                }
            });
        }
    }

    private static void replaceWorkSource(Object[] args) {
        if (args == null) {
            return;
        }
        for (int i = 0; i < args.length; i++) {
            if (args[i] instanceof WorkSource) {
                args[i] = null;
                break;
            }
        }
    }

    private static Object onHandleError(InvocationTargetException e) throws Throwable {
        if (e.getCause() instanceof SecurityException) {
            return 0;
        }
        throw e.getCause();
    }

    private static String getHostPkg() {
        return xin.micro.blackbox.share.process.ProcessCore.getInstance().getHostPackageName();
    }

    private static boolean isAppPkg(String pkg) {
        return xin.micro.blackbox.client.managers.BPackageManager.get()
                .isInstalled(pkg, xin.micro.blackbox.client.BClient.getUserId());
    }
}
