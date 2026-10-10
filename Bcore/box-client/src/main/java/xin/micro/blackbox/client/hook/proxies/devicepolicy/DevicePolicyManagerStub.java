package xin.micro.blackbox.client.hook.proxies.devicepolicy;

import android.content.ComponentName;
import android.content.Context;

import java.lang.reflect.Method;

import mirror.android.app.admin.IDevicePolicyManager;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ResultStaticMethodHook;
import xin.micro.blackbox.client.hook.base.StaticMethodHook;
import xin.micro.blackbox.share.process.ProcessCore;

/**
 * Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.devicepolicy.DevicePolicyManagerStub}.
 *
 * <p>Reports the vapp itself as device owner and rewrites the package for the storage-encryption
 * query.</p>
 */
public class DevicePolicyManagerStub extends BinderInvocationStub {

    public DevicePolicyManagerStub() {
        super(ServiceManager.getService.call(Context.DEVICE_POLICY_SERVICE));
    }

    @Override
    protected Object getWho() {
        return IDevicePolicyManager.Stub.asInterface.call(
                ServiceManager.getService.call(Context.DEVICE_POLICY_SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.DEVICE_POLICY_SERVICE);
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new StaticMethodHook("getDeviceOwnerComponent") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                return new ComponentName(BClient.getVPackageName(), "");
            }
        });
        addMethodHook(new StaticMethodHook("getStorageEncryptionStatus") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                if (args != null && args.length > 0) {
                    args[0] = ProcessCore.getInstance().getHostPackageName();
                }
                return super.hook(who, method, args);
            }
        });
        // Ported from the upstream snapshot's IDevicePolicyManagerProxy: report the virtual app
        // itself as the owner and the device as provisioned, so management-aware apps initialise.
        addMethodHook(new StaticMethodHook("getDeviceOwnerName") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                return BClient.getVPackageName();
            }
        });
        addMethodHook(new StaticMethodHook("getProfileOwnerName") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                return BClient.getVPackageName();
            }
        });
        addMethodHook(new ResultStaticMethodHook("isDeviceProvisioned", true));
    }
}
