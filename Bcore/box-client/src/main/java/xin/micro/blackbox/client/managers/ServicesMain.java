package xin.micro.blackbox.client.managers;

import android.os.Bundle;
import android.os.IBinder;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.StubManifest;
import xin.micro.blackbox.utils.compat.BundleCompat;
import xin.micro.blackbox.utils.provider.ProviderCall;

// Micro
// frameworks下使用此
// client以ipc调用BlackBoxService??
public class ServicesMain {
    private static ServicesMain instance = new ServicesMain();
    private static final ThreadLocal<Boolean> sResolvingService = ThreadLocal.withInitial(() -> false);

    private ServicesMain() {

    }

    public static ServicesMain getInstance() {
        return instance;
    }

    private Map<String, IBinder> mServices = new HashMap<>();

    // getService 通过ipc跨进程binder
    public IBinder getService(String name) {
        IBinder binder = mServices.get(name);
        if (binder != null && binder.isBinderAlive()) {
            return binder;
        }
        if (Boolean.TRUE.equals(sResolvingService.get())) {
            return null;
        }
        sResolvingService.set(true);
        try {
            Bundle bundle = new Bundle();
            bundle.putString("_VM_|_server_name_", name);
            Bundle vm = ProviderCall.callSafely(StubManifest.getBindProvider(), "VM", null, bundle);
            if (vm == null) {
                return null;
            }
            binder = BundleCompat.getBinder(vm, "_VM_|_server_");
            if (binder != null && binder.isBinderAlive()) {
                mServices.put(name, binder);
            }
            return binder;
        } finally {
            sResolvingService.set(false);
        }
    }
}
