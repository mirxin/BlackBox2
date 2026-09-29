package xin.micro.blackbox.client.hook.proxies.os.storage;

import android.os.IInterface;
import android.os.Process;

import java.io.File;
import java.lang.reflect.Method;

import mirror.android.os.ServiceManager;
import mirror.android.os.mount.IMountService;
import mirror.android.os.storage.IStorageManager;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.MethodHook;
import xin.micro.blackbox.client.managers.BStorageManager;
import xin.micro.blackbox.utils.compat.BuildCompat;

public class StorageManagerStub extends BinderInvocationStub {

    public StorageManagerStub() {
        super(ServiceManager.getService.call("mount"));
    }

    @Override
    protected Object getWho() {
        IInterface mount;
        if (BuildCompat.isOreo()) {
            mount = IStorageManager.Stub.asInterface.call(ServiceManager.getService.call("mount"));
        } else {
            mount = IMountService.Stub.asInterface.call(ServiceManager.getService.call("mount"));
        }
        return mount;
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService("mount");
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new GetVolumeList());
        addMethodHook(new Mkdirs());
    }

    static class GetVolumeList extends MethodHook {

        @Override
        protected String getMethodName() {
            return "getVolumeList";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (args == null) {
                return BStorageManager.get().getVolumeList(Process.myUid(), null, 0, BClient.getUserId());
            }
            int uid = (int) args[0];
            String packageName = (String) args[1];
            int flags = (int) args[2];
            return BStorageManager.get().getVolumeList(uid, packageName, flags, BClient.getUserId());
        }
    }

    static class Mkdirs extends MethodHook {

        @Override
        protected String getMethodName() {
            return "mkdirs";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (args == null || args.length == 0 || !(args[0] instanceof String)) {
                return method.invoke(who, args);
            }
            String path = (String) args[0];

            // 关键：不要透传到 system_server，直接在 app 进程本地创建
            File dir = new File(path);
            if (dir.exists()) {
                return true;
            }
            try {
                return dir.mkdirs();
            } catch (Throwable t) {
                return false;
            }
        }
    }
}