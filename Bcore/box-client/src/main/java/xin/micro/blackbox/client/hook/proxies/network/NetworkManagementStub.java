package xin.micro.blackbox.client.hook.proxies.network;

import android.os.Process;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.server.user.BUserHandle;

// INetworkManagementService hooks: replace the guest uid at args[0] with the host uid.
public final class NetworkManagementStub {
    private static final String TAG = "NetworkManagementStub";
    private static final String DESCRIPTOR = "android.os.INetworkManagementService";
    private static final String SERVICE = "network_management";

    private NetworkManagementStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; network_management hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            // uid is always at index 0.
            hooks.put("setUidCleartextNetworkPolicy", new ReplaceUidHook("setUidCleartextNetworkPolicy"));
            hooks.put("setUidOnMeteredNetworkDenylist",
                    new ReplaceUidHook("setUidOnMeteredNetworkDenylist"));
            hooks.put("setUidOnMeteredNetworkAllowlist",
                    new ReplaceUidHook("setUidOnMeteredNetworkAllowlist"));

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register network_management hooks", t);
        }
    }

    static final class ReplaceUidHook extends BinderMethodHook {

        private final String methodName;

        ReplaceUidHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof Integer) {
                final int uid = (Integer) args[0];
                if (uid == BClient.getVuid() || uid == BUserHandle.getAppId(Process.myUid())) {
                    args[0] = Process.myUid();
                }
            }
            return NativeCalls.callQuietly(SERVICE, methodName, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
