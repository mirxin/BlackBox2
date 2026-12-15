package xin.micro.blackbox.client.hook.proxies.hardware;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/**
 * Sensor-privacy service ({@code sensor_privacy})，走 native binder 拦截。
 *
 * <p>Ported from the upstream snapshot's {@code service/ISensorPrivacyManagerProxy}. The guest must
 * never inherit the host's global sensor toggles, otherwise it is denied mic/camera even though it
 * holds the permission.</p>
 *
 * <p><b>AIDL 方法名核对（AOSP 16 / rec）</b>：{@code ISensorPrivacyManager.aidl} 上只有
 * {@code isSensorPrivacyEnabled()} 与 {@code isIndividualSensorPrivacyEnabled(int userId, int
 * sensor)}；旧代码登记的 {@code isSensorPrivacyEnabledForUser} /
 * {@code isSensorPrivacyEnabledForProfile} / {@code isSensorPrivacyEnabledForCurrentUser} 在该
 * AIDL 里不存在（是更早期/厂商形态）。现在按实际方法名登记：{@code SensorPrivacyManager
 * .isSensorPrivacyEnabled(sensor, userId)} 调的是 {@code isIndividualSensorPrivacyEnabled}，
 * 一并回答 {@code false}。</p>
 */
public final class SensorPrivacyStub {
    private static final String TAG = "SensorPrivacyStub";
    /** AIDL 的 {@code DESCRIPTOR}。 */
    private static final String DESCRIPTOR = "android.hardware.ISensorPrivacyManager";
    /** ServiceManager 里的名字（{@code Context.SENSOR_PRIVACY_SERVICE}）。 */
    private static final String SERVICE = "sensor_privacy";

    private SensorPrivacyStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; sensor privacy hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("isSensorPrivacyEnabled", new ConstantHook(Boolean.FALSE));
            hooks.put("isIndividualSensorPrivacyEnabled", new ConstantHook(Boolean.FALSE));
            // setSensorPrivacy / setIndividualSensorPrivacy* stay untouched (forwarded to host).
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register sensor privacy hooks", t);
        }
    }

    /** 固定返回值；{@code interceptNull} 用于「正确答案就是 null」或 void 方法。 */
    static final class ConstantHook extends BinderMethodHook {
        private final Object result;
        private final boolean interceptNull;

        ConstantHook(Object result) {
            this(result, false);
        }

        ConstantHook(Object result, boolean interceptNull) {
            this.result = result;
            this.interceptNull = interceptNull;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            return result;
        }

        @Override
        protected boolean returnsNullResult() {
            return interceptNull;
        }
    }
}
