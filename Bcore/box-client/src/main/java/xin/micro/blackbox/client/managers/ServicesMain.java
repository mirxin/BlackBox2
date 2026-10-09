package xin.micro.blackbox.client.managers;

import android.os.Bundle;
import android.os.IBinder;

import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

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

    private Map<String, IBinder> mServices = new ConcurrentHashMap<>();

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

    /**
     * 丢弃某个服务端的缓存 binder。
     *
     * <p>当服务端进程被系统冻结或重启后，旧 binder 可能仍然
     * {@code isBinderAlive() == true}（冻结时进程没死），导致客户端一直拿着它重试并
     * 持续失败。收到 {@code DeadObjectException} 后调用这里，下一次 getService()
     * 会重新通过 BindProvider 拿 binder —— 这一步会顺带让系统把服务端进程重新拉回
     * 前台/重新启动。</p>
     */
    public void invalidate(String name) {
        mServices.remove(name);
    }

    public void invalidateAll() {
        mServices.clear();
    }
}
