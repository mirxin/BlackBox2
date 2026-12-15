package xin.micro.blackbox.client.hook.proxies.vibrator;

import android.os.Process;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.share.process.ProcessCore;

/**
 * Android 12+ {@code VibratorManagerService}（{@code vibrator_manager}），走 native binder 拦截。
 *
 * <p>把 {@code uid} 归一成宿主 uid、{@code opPkg} 归一成宿主包名再问真实服务 —— 振动本来就需要
 * 宿主自己的 {@code VIBRATE} 权限，这与「访客以宿主身份运行」的整体模型一致。</p>
 *
 * <p><b>AIDL 方法名核对（AOSP 16 / rec）</b>：rec 的 {@code IVibratorManagerService.aidl} 只有
 * {@code vibrate} / {@code setAlwaysOnEffect} / {@code cancelVibrate} 等 8 个方法，旧代码登记的
 * {@code performHapticFeedback} / {@code performHapticFeedbackForInputDevice} 在该 AIDL 里不存在
 * （haptic feedback 走 {@code vibrate}），故按实际方法名只登记存在的两项，另外两项丢弃。</p>
 */
public final class VibratorManagerStub {
    private static final String TAG = "VibratorManagerStub";
    /** AIDL 的 {@code DESCRIPTOR}。 */
    private static final String DESCRIPTOR = "android.os.IVibratorManagerService";
    /** ServiceManager 里的名字（{@code Context.VIBRATOR_MANAGER_SERVICE}）。 */
    private static final String SERVICE = "vibrator_manager";

    private VibratorManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; vibrator manager hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            // 签名都是 (uid, opPkg, ...)：前两个参数固定。
            hooks.put("vibrate", new VibrateHook("vibrate"));
            hooks.put("setAlwaysOnEffect", new VibrateHook("setAlwaysOnEffect"));
            // cancelVibrate 不需要身份校验（只按 usageFilter + token），交给真实服务即可。
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register vibrator manager hooks", t);
        }
    }

    /** 把 {@code uid}/{@code opPkg} 改写为宿主身份后问真实服务。 */
    static final class VibrateHook extends BinderMethodHook {
        private final String method;

        VibrateHook(String method) {
            this.method = method;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null) {
                if (args.length > 0 && args[0] instanceof Integer) {
                    args[0] = Process.myUid();
                }
                // opPkg 是第一个 / 唯一的 String 参数（deviceId 是 int，reason 在它之后）。
                for (int i = 1; i < args.length; i++) {
                    if (args[i] instanceof String) {
                        args[i] = ProcessCore.getInstance().getHostPackageName();
                        break;
                    }
                }
            }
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
