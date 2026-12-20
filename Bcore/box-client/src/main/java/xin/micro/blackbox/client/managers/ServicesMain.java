package xin.micro.blackbox.client.managers;

import android.os.Bundle;
import android.os.IBinder;

import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

import xin.micro.blackbox.share.StubManifest;
import xin.micro.blackbox.utils.compat.BundleCompat;
import xin.micro.blackbox.utils.provider.ProviderCall;

public class ServicesMain {
    // Guards against re-entrant resolution while the BindProvider call is in flight.
    private static final ThreadLocal<Boolean> resolvingService = ThreadLocal.withInitial(() -> false);
    private static final ServicesMain instance = new ServicesMain();
    private final Map<String, IBinder> services = new ConcurrentHashMap<>();

    private ServicesMain() {

    }

    public static ServicesMain getInstance() {
        return instance;
    }

    public IBinder getService(String name) {
        IBinder binder = services.get(name);
        if (binder != null && binder.isBinderAlive()) {
            return binder;
        }
        if (Boolean.TRUE.equals(resolvingService.get())) {
            return null;
        }
        resolvingService.set(true);
        try {
            Bundle bundle = new Bundle();
            bundle.putString("_VM_|_server_name_", name);
            Bundle vm = ProviderCall.callSafely(StubManifest.getBindProvider(), "VM", null, bundle);
            if (vm == null) {
                return null;
            }
            binder = BundleCompat.getBinder(vm, "_VM_|_server_");
            if (binder != null && binder.isBinderAlive()) {
                services.put(name, binder);
            }
            return binder;
        } finally {
            resolvingService.set(false);
        }
    }

    /** Drop a cached binder; a frozen/restarted server process can still report isBinderAlive(). */
    public void invalidate(String name) {
        services.remove(name);
    }

    public void invalidateAll() {
        services.clear();
    }
}
