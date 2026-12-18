package xin.micro.blackbox.client.hook.proxies.bluetooth;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.config.DeviceConfig;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/**
 * 蓝牙服务（{@code IBluetooth}），走 native binder 拦截。
 *
 * <p>Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.bluetooth.BluetoothStub}。
 * BlackBox 以前完全没有蓝牙 hook，访客能通过 {@code BluetoothAdapter.getAddress()} 读到设备的
 * 真实蓝牙 MAC（稳定的硬件标识符）。这里返回固定的不可路由本地管理地址，与
 * {@code TelephonyManagerStub} / {@code WifiManagerStub} 的标识符策略一致。</p>
 *
 * <h3>按契约 §7.3：删掉 {@code registerAdapter} 那层 Proxy 包装</h3>
 *
 * <p>旧实现 hook {@code registerAdapter}，把返回的 adapter binder 包一层
 * {@code java.lang.reflect.Proxy} 来接管它的 {@code getAddress}。新做法是
 * <b>直接登记 {@code android.bluetooth.IBluetooth}</b>：任何 adapter binder 的调用都经过同一个
 * {@code IPCThreadState::transact} 入口，不需要包一层对象。这同时消除了 reflect.Proxy 流到 JNI
 * 的风险（{@code AGENTS_MEMORY} §3.3 的 CheckJNI abort）。</p>
 *
 * <h3>服务名</h3>
 *
 * <p>旧代码按 {@code SDK_INT >= JELLY_BEAN_MR1} 在 {@code bluetooth_manager} / {@code bluetooth}
 * 之间选。本模块 {@code minSdkVersion} 是 23（Android 6），分支恒真，统一用
 * {@code bluetooth_manager}；描述符与 {@code ServiceManager} 名字是独立的两个东西，
 * 描述符恒为 {@code android.bluetooth.IBluetooth}。</p>
 */
public final class BluetoothStub {
    private static final String TAG = "BluetoothStub";

    /**
     * AIDL 的 {@code DESCRIPTOR}：16 的 .aidl 不在 frameworks/base 标准路径，以 mirror 的
     * {@code RefClass.load("android.bluetooth.IBluetooth")} 为准（运行期由 framework 类名反查）。
     */
    private static final String DESCRIPTOR = "android.bluetooth.IBluetooth";

    private static final String SERVICE = "bluetooth_manager";

    private static final String FAKE_ADDRESS = "02:00:00:00:00:00";

    private BluetoothStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; bluetooth hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("getAddress", new GetAddressHook());

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // 注册期异常在 HookManager.init() 的早期路径上，抛出去会打断后面所有服务。
            Log.e(TAG, "unable to register bluetooth hooks", t);
        }
    }

    private static String fakeAddress() {
        return DeviceConfig.get().bluetoothMacOr(FAKE_ADDRESS);
    }

    /**
     * {@code getAddress()} —— 直接给伪地址。
     *
     * <p>注意这是<b>截断型</b>：真实服务返回的地址是宿主的硬件 MAC，绝不能让它漏出去。
     * 声明了 {@link #returnsNullResult()} 只是为了防御「伪地址被配成 null」这种配置错误 ——
     * 那时仍然本地截断，不回落到真实值。</p>
     */
    static final class GetAddressHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            final String address = fakeAddress();
            return address != null ? address : FAKE_ADDRESS;
        }
    }
}
