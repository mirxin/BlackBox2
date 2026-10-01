package xin.micro.blackbox.client.hook.proxies.vibrator;

import android.content.Context;
import android.os.IBinder;
import android.os.Process;

import java.lang.reflect.Method;

import mirror.android.os.ServiceManager;
import mirror.com.android.internal.os.IVibratorService;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ReplaceCallingPkgMethodHook;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.vibrator.VibratorStub}.
 *
 * <p>Fixes the uid/pkgs passed to the vibrator service so a vapp cannot be identified by the uid it
 * vibrates with (and so vibration actually works under the host uid).</p>
 */
public class VibratorStub extends BinderInvocationStub {

    public VibratorStub() {
        super(ServiceManager.getService.call(Context.VIBRATOR_SERVICE));
    }

    @Override
    protected Object getWho() {
        IBinder binder = ServiceManager.getService.call(Context.VIBRATOR_SERVICE);
        if (binder == null || IVibratorService.Stub.asInterface == null) {
            return null;
        }
        return IVibratorService.Stub.asInterface.call(binder);
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.VIBRATOR_SERVICE);
    }

    @Override
    public boolean isBadEnv() {
        // 关键：Stub 类或 asInterface 方法不存在时，直接判定为不支持
        return (IVibratorService.Stub.TYPE == null || IVibratorService.Stub.asInterface == null);
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        // Samsung
        addMethodHook(new VibrateMethodHook("vibrateMagnitude"));
        addMethodHook(new VibrateMethodHook("vibratePatternMagnitude"));
        addMethodHook(new VibrateMethodHook("vibrate"));
        addMethodHook(new VibrateMethodHook("vibratePattern"));
    }

    private static final class VibrateMethodHook extends ReplaceCallingPkgMethodHook {

        private VibrateMethodHook(String name) {
            super(name);
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (args != null && args.length > 0 && args[0] instanceof Integer) {
                args[0] = Process.myUid();
            }
            return super.hook(who, method, args);
        }
    }
}
