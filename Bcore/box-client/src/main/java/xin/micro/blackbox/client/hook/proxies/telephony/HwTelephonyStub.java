package xin.micro.blackbox.client.hook.proxies.telephony;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.telephony.HwTelephonyStub}.
 *
 * <p>Huawei-specific telephony service ({@code phone_huawei}). {@code getUniqueDeviceId} is a
 * device-identifier leak; consistent with BlackBox's {@code TelephonyManagerStub} it returns an
 * empty string rather than VirtualBox's {@code VDeviceConfig} fake id.</p>
 *
 * <p><b>描述符来源说明</b>：{@code IHwTelephony} 是华为厂商接口，AOSP 源码目录
 * {@code /media/micro/WorkSpace/rec} 下没有对应的 {@code IHwTelephony.aidl}；这里的描述符
 * {@code com.android.internal.telephony.IHwTelephony} 取自旧代码的 mirror
 * {@code mirror.com.android.internal.telephony.IHwTelephony}（其类名字符串即接口全限定名）。
 * 没有该接口的 ROM 上 {@code interfaceOf} 会返回 null，本类自动跳过登记。</p>
 */
public final class HwTelephonyStub {
    private static final String TAG = "HwTelephonyStub";
    /** 接口全限定名（AOSP rec 下无此 AIDL，取自旧 mirror 的类名）。 */
    private static final String DESCRIPTOR = "com.android.internal.telephony.IHwTelephony";
    /** ServiceManager 里的名字。 */
    private static final String SERVICE = "phone_huawei";

    private HwTelephonyStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable (vendor interface); huawei telephony hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("getUniqueDeviceId", new ConstantHook(""));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register huawei telephony hooks", t);
        }
    }

    /** 截断型：恒返回空串（与旧实现一致）。 */
    static final class ConstantHook extends BinderMethodHook {
        private final Object result;

        ConstantHook(Object result) {
            this.result = result;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            return result;
        }
    }
}
