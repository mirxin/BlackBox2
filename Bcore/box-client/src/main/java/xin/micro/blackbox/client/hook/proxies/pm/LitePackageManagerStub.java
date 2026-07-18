package xin.micro.blackbox.client.hook.proxies.pm;

import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.ProviderInfo;
import android.content.pm.ResolveInfo;
import android.content.pm.ServiceInfo;
import android.os.IInterface;
import android.os.IBinder;
import android.os.Process;
import android.util.Log;

import java.lang.reflect.Method;
import java.util.List;

import android.os.Build;
import mirror.android.app.ActivityThread;
import mirror.android.app.ContextImpl;
import mirror.android.content.pm.ParceledListSlice;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.MethodHook;
import xin.micro.blackbox.client.hook.env.ClientSystemEnv;
import xin.micro.blackbox.utils.ComponentUtils;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.utils.Reflector;
import xin.micro.blackbox.utils.compat.BuildCompat;
import xin.micro.blackbox.utils.compat.ParceledListSliceCompat;


public class LitePackageManagerStub extends BinderInvocationStub implements IInterface{
    public static final String TAG = "PackageManagerStub";

    @Override
    public IBinder asBinder(){
        return ActivityThread.sPackageManager.get().asBinder();
    }

    public LitePackageManagerStub() {
        super(ActivityThread.sPackageManager.get().asBinder());
    }

    @Override
    protected Object getWho() {
        return ActivityThread.sPackageManager.get();
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {

        ActivityThread.sPackageManager.set((IInterface) proxyInvocation);
        replaceSystemService("package");
        Object systemContext = ActivityThread.getSystemContext.call(BClient.mainThread());
        PackageManager packageManager = ContextImpl.mPackageManager.get(systemContext);
        if (packageManager != null) {
            try {
                Reflector.on("android.app.ApplicationPackageManager")
                        .field("mPM")
                        .set(packageManager, proxyInvocation);
            } catch (Exception e) {
                e.printStackTrace();
            }
        }
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }


    // @Override
    // public Object invoke(Object proxy, Method method, Object[] args) throws Throwable {
    //     return method.invoke(ActivityThread.sPackageManager.get(), args);
    // }
}
