package xin.micro.blackbox.client.frameworks;

import android.content.Context;
import android.content.Intent;
import android.os.IBinder;
import android.os.Process;
import android.os.Bundle;
import java.util.HashMap;
import java.util.Map;
import xin.micro.blackbox.client.StubManifest;
import xin.micro.blackbox.utils.provider.ProviderCall;
import xin.micro.blackbox.utils.compat.BuildCompat;
import xin.micro.blackbox.utils.compat.BundleCompat;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.Slog;

// Micro
// frameworks下使用此
// client以ipc调用BlackBoxService??
public class ServicesMain {
    private static ServicesMain instance = new ServicesMain();

    private ServicesMain() {

    }

    public static ServicesMain getInstance() {
        return instance;
    }

    private Map<String, IBinder> mServices = new HashMap<>();

    // getService 通过ipc跨进程binder
    public IBinder getService(String name) {
        try {
            throw new RuntimeException("Unexpected");
        } catch (Exception e) {
            Slog.i("FixMico", "X Process "+Process.myPid()+" T:"+ProcessCore.getInstance().getProcessType()+e.toString());
            e.printStackTrace();
        }
        IBinder binder = mServices.get(name);
        if (binder != null && binder.isBinderAlive()) {
            return binder;
        }
        Bundle bundle = new Bundle();
        bundle.putString("_VM_|_server_name_", name);
        Bundle vm = ProviderCall.callSafely(StubManifest.getBindProvider(), "VM", null, bundle);
        assert vm != null;
        binder = BundleCompat.getBinder(vm, "_VM_|_server_");
        mServices.put(name, binder);
        return binder;
    }
}
