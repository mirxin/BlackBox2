package xin.micro.blackbox.client.hook.proxies.network;

import android.os.Process;

import java.lang.reflect.Method;

import mirror.android.os.INetworkManagementService;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ReplaceUidMethodHook;
import xin.micro.blackbox.client.hook.base.StaticMethodHook;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.network.NetworkManagementStub}.
 *
 * <p>Rewrites the virtual uid back to the host uid for the network management service.</p>
 */
public class NetworkManagementStub extends BinderInvocationStub {

    private static final String SERVICE = "network_management";

    public NetworkManagementStub() {
        super(ServiceManager.getService.call(SERVICE));
    }

    @Override
    protected Object getWho() {
        return INetworkManagementService.Stub.asInterface.call(ServiceManager.getService.call(SERVICE));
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
        addMethodHook(new ReplaceUidMethodHook("setUidCleartextNetworkPolicy", 0));
        addMethodHook(new ReplaceUidMethodHook("setUidMeteredNetworkBlacklist", 0));
        addMethodHook(new ReplaceUidMethodHook("setUidMeteredNetworkWhitelist", 0));
        addMethodHook(new StaticMethodHook("getNetworkStatsUidDetail") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                if (args != null && args.length > 0 && args[0] instanceof Integer
                        && (int) args[0] == BClient.getVUid()) {
                    args[0] = Process.myUid();
                }
                return super.hook(who, method, args);
            }
        });
    }
}
