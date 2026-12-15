package xin.micro.blackbox.client.hook.proxies.vibrator;

import android.os.Process;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * Legacy vibrator service ({@code vibrator})，走 native binder 拦截。
 *
 * <p>Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.vibrator.VibratorStub}. Only used before Android 12; the
 * interface is {@code android.os.IVibratorService} (there is no .aidl in the rec tree because the
 * service itself was removed in S+). On ROMs without the interface {@link
 * NativeCalls#interfaceOf(String)} returns null and the hooks are skipped.</p>
 */
public final class VibratorStub {
    private static final String TAG = "VibratorStub";
    /** AIDL 的 {@code DESCRIPTOR}（老 ROM 上 {@code IVibratorService} 的定义）。 */
    private static final String DESCRIPTOR = "android.os.IVibratorService";
    /** ServiceManager 里的名字（{@code Context.VIBRATOR_SERVICE}）。 */
    private static final String SERVICE = "vibrator";

    private VibratorStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; vibrator hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            // Samsung 的四个振动入口；签名都是 (uid, ..., packageName, ...)。
            hooks.put("vibrateMagnitude", new VibrateHook("vibrateMagnitude"));
            hooks.put("vibratePatternMagnitude", new VibrateHook("vibratePatternMagnitude"));
            hooks.put("vibrate", new VibrateHook("vibrate"));
            hooks.put("vibratePattern", new VibrateHook("vibratePattern"));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register vibrator hooks", t);
        }
    }

    /**
     * {@code (uid, ...)}：把第一个 int 参数归一成宿主 uid，再把第一个包名参数换成宿主包名，
     * 然后问真实服务。
     */
    static final class VibrateHook extends BinderMethodHook {
        private final String method;

        VibrateHook(String method) {
            this.method = method;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof Integer) {
                args[0] = Process.myUid();
            }
            MethodParameterUtils.replaceFirstAppPkg(args);
            try {
                return NativeCalls.call(SERVICE, method, args);
            } catch (RuntimeException e) {
                throw e;
            } catch (Error e) {
                throw e;
            } catch (Throwable t) {
                throw new RuntimeException(t);
            }
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
