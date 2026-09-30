package xin.micro.blackbox.client.hook.proxies.telephony;

import android.os.IBinder;

import java.lang.reflect.Method;

import mirror.android.os.ServiceManager;
import mirror.com.android.internal.telephony.IHwTelephony;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.MethodHook;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.telephony.HwTelephonyStub}.
 *
 * <p>Huawei-specific telephony service ({@code phone_huawei}). {@code getUniqueDeviceId} is a
 * device-identifier leak; consistent with BlackBox's {@code TelephonyManagerStub} it returns an
 * empty string rather than VirtualBox's {@code VDeviceConfig} fake id.</p>
 */
public class HwTelephonyStub extends BinderInvocationStub {

    private static final String SERVICE = "phone_huawei";

    public HwTelephonyStub() {
        super(ServiceManager.getService.call(SERVICE));
    }

    @Override
    protected Object getWho() {
        IBinder binder = ServiceManager.getService.call(SERVICE);
        if (binder == null || IHwTelephony.Stub.asInterface == null) {
            return null;
        }
        return IHwTelephony.Stub.asInterface.call(binder);
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(SERVICE);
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
                return "getUniqueDeviceId";
            }

            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                return "";
            }
        });
    }
}
