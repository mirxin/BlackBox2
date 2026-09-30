package xin.micro.blackbox.client.hook.proxies.bluetooth;

import android.os.Build;
import android.os.IInterface;

import java.lang.reflect.InvocationHandler;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;

import mirror.android.bluetooth.IBluetooth;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.config.DeviceConfig;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.MethodHook;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.bluetooth.BluetoothStub}.
 *
 * <p>BlackBox previously had no Bluetooth hook, so a vapp could read the device's real Bluetooth
 * MAC (a stable hardware identifier) via {@code BluetoothAdapter.getAddress()}. VirtualBox fakes
 * this from {@code VDeviceConfig}; BlackBox has no device-config subsystem, so this port returns a
 * fixed non-routable locally-administered address, matching BlackBox's existing blank-identifier
 * policy in {@code TelephonyManagerStub}.</p>
 *
 * <p>Note: VirtualBox's own {@code ResultBinderMethodProxy} never invokes the wrapped method (it
 * extends {@code AutoResultStaticMethodProxy}), so this port calls the original itself before
 * wrapping the returned {@code IBluetooth}.</p>
 */
public class BluetoothStub extends BinderInvocationStub {

    private static final String FAKE_ADDRESS = "02:00:00:00:00:00";

    private static String fakeAddress() {
        DeviceConfig config = DeviceConfig.get();
        return config.hasBluetoothMac() ? config.bluetoothMac : FAKE_ADDRESS;
    }

    private static final String SERVER_NAME =
            Build.VERSION.SDK_INT >= Build.VERSION_CODES.JELLY_BEAN_MR1
                    ? "bluetooth_manager" : "bluetooth";

    public BluetoothStub() {
        super(ServiceManager.getService.call(SERVER_NAME));
    }

    @Override
    protected Object getWho() {
        if (IBluetooth.Stub.asInterface == null) {
            return null;
        }
        return IBluetooth.Stub.asInterface.call(ServiceManager.getService.call(SERVER_NAME));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(SERVER_NAME);
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new MethodHook() {
            @Override
            protected String getMethodName() {
                return "getAddress";
            }

            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                return fakeAddress();
            }
        });
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.JELLY_BEAN_MR1) {
            addMethodHook(new MethodHook() {
                @Override
                protected String getMethodName() {
                    return "registerAdapter";
                }

                @Override
                protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                    final IInterface base = (IInterface) method.invoke(who, args);
                    if (base == null) {
                        return null;
                    }
                    return Proxy.newProxyInstance(base.getClass().getClassLoader(),
                            base.getClass().getInterfaces(), new InvocationHandler() {
                                @Override
                                public Object invoke(Object proxy, Method m, Object[] a) throws Throwable {
                                    if ("getAddress".equals(m.getName())) {
                                        return fakeAddress();
                                    }
                                    return m.invoke(base, a);
                                }
                            });
                }
            });
        }
    }
}
