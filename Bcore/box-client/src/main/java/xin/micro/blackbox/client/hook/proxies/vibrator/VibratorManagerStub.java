package xin.micro.blackbox.client.hook.proxies.vibrator;

import android.content.Context;
import android.os.IBinder;
import android.os.Process;

import java.lang.reflect.Method;

import mirror.android.os.IVibratorManagerService;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.StaticMethodHook;

/**
 * Android 12+（{@code VibratorManagerService}）的振动代理。
 *
 * <p>{@link VibratorStub} 从 S 起被 {@code HookManager} 跳过（那个服务已经不存在），
 * 而新服务没人接管。于是 S+ 上访客的振动调用带着「访客包名 + 宿主 uid」落到系统：
 * {@code VibratorManagerService} 会按 (uid, opPkg) 查 {@code OP_VIBRATE}，包名与 uid 对不上
 * → appops 返回 {@code MODE_ERRORED} → 振动静默失效；部分 ROM 上直接抛
 * {@code SecurityException: Package <guest> does not belong to uid <host>}，
 * 若调用点没 try/catch 就杀掉访客进程。</p>
 *
 * <p>本类把 {@code uid} 归一成宿主 uid、{@code opPkg} 归一成宿主包名 —— 振动本来就需要
 * 宿主自己的 {@code VIBRATE} 权限，这与「访客以宿主身份运行」的整体模型一致。</p>
 */
public class VibratorManagerStub extends BinderInvocationStub {

    public static final String TAG = "VibratorManagerStub";

    public VibratorManagerStub() {
        super(ServiceManager.getService.call(Context.VIBRATOR_MANAGER_SERVICE));
    }

    @Override
    protected Object getWho() {
        IBinder binder = ServiceManager.getService.call(Context.VIBRATOR_MANAGER_SERVICE);
        if (binder == null || IVibratorManagerService.Stub.asInterface == null) {
            return null;
        }
        return IVibratorManagerService.Stub.asInterface.call(binder);
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.VIBRATOR_MANAGER_SERVICE);
    }

    @Override
    public boolean isBadEnv() {
        return IVibratorManagerService.Stub.TYPE == null
                || IVibratorManagerService.Stub.asInterface == null;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        // 全部振动入口的签名都是 (uid, deviceId, opPkg, ...)，前三个参数固定。
        addMethodHook(new VibrateHook("vibrate"));
        addMethodHook(new VibrateHook("setAlwaysOnEffect"));
        addMethodHook(new VibrateHook("performHapticFeedback"));
        addMethodHook(new VibrateHook("performHapticFeedbackForInputDevice"));
        // 取消不需要身份校验（只按 usageFilter + token），交给真实服务即可。
        addMethodHook(new StaticMethodHook("cancelVibrate"));
    }

    /**
     * 把 {@code uid}/{@code opPkg} 改写为宿主身份。
     *
     * <p>用 {@link StaticMethodHook} 而不是逐方法手写：签名差异只在后面几个参数上，
     * 前三个位置在所有版本上都稳定。</p>
     */
    private static final class VibrateHook extends StaticMethodHook {

        private VibrateHook(String name) {
            super(name);
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (args != null) {
                if (args.length > 0 && args[0] instanceof Integer) {
                    args[0] = Process.myUid();
                }
                // opPkg 是第一个 / 唯一的 String 参数（deviceId 是 int，reason 在它之后）。
                for (int i = 1; i < args.length; i++) {
                    if (args[i] instanceof String) {
                        args[i] = xin.micro.blackbox.share.process.ProcessCore.getInstance()
                                .getHostPackageName();
                        break;
                    }
                }
            }
            return super.hook(who, method, args);
        }
    }
}
