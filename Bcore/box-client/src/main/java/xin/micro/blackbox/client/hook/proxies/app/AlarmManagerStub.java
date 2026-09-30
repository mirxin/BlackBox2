package xin.micro.blackbox.client.hook.proxies.app;

import android.content.Context;
import android.os.Build;
import android.os.IInterface;
import android.os.WorkSource;

import java.lang.reflect.Method;

import mirror.android.app.IAlarmManager;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ResultStaticMethodHook;
import xin.micro.blackbox.client.hook.base.StaticMethodHook;
import xin.micro.blackbox.share.process.ProcessCore;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.alarm.AlarmManagerStub}.
 *
 * <p>Rewrites the package/WorkSource for alarm scheduling and blocks {@code setTime} /
 * {@code setTimeZone} so a vapp cannot change global time settings.</p>
 */
public class AlarmManagerStub extends BinderInvocationStub {

    public AlarmManagerStub() {
        super(ServiceManager.getService.call(Context.ALARM_SERVICE));
    }

    @Override
    protected Object getWho() {
        return IAlarmManager.Stub.asInterface.call(ServiceManager.getService.call(Context.ALARM_SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.ALARM_SERVICE);
        android.app.AlarmManager alarmManager = (android.app.AlarmManager)
                ProcessCore.getInstance().getContext().getSystemService(Context.ALARM_SERVICE);
        if (mirror.android.app.AlarmManager.mService != null) {
            try {
                mirror.android.app.AlarmManager.mService.set(alarmManager, (IInterface) proxyInvocation);
            } catch (Exception e) {
                e.printStackTrace();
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
        addMethodHook(new StaticMethodHook("set") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N
                        && args != null && args.length > 0 && args[0] instanceof String) {
                    args[0] = ProcessCore.getInstance().getHostPackageName();
                }
                if (args != null) {
                    for (int i = 0; i < args.length; i++) {
                        if (args[i] instanceof WorkSource) {
                            args[i] = null;
                            break;
                        }
                    }
                }
                try {
                    return super.hook(who, method, args);
                } catch (Throwable e) {
                    e.printStackTrace();
                }
                return 0;
            }
        });
        addMethodHook(new ResultStaticMethodHook("setTime",
                Build.VERSION.SDK_INT >= Build.VERSION_CODES.LOLLIPOP ? Boolean.FALSE : null));
        addMethodHook(new ResultStaticMethodHook("setTimeZone", null));
    }
}
