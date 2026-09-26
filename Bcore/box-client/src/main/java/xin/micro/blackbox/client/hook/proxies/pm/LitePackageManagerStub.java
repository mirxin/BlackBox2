package xin.micro.blackbox.client.hook.proxies.pm;

import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.os.IBinder;
import android.os.IInterface;
import android.os.Parcel;
import android.os.Parcelable;
import android.os.Process;
import android.util.Log;

import java.lang.reflect.Field;
import java.lang.reflect.InvocationHandler;
import java.lang.reflect.Method;
import java.lang.reflect.Modifier;
import java.lang.reflect.Proxy;
import java.util.HashMap;
import java.util.List;
import java.util.Arrays;

import mirror.android.app.ActivityThread;
import mirror.android.app.ContextImpl;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.utils.Reflector;
import xin.micro.blackbox.client.hook.base.BinderInvocationStubX;
import xin.micro.blackbox.client.hook.base.BinderMethodHook;

// ... 其他 import

public class LitePackageManagerStub extends BinderInvocationStubX {
    public static final String TAG = "PackageManagerStub";

    private IInterface originalPackageManager;
    private IBinder originalBinder;
    // 继承字段 IBinder proxyBinder, IInterface proxyIInterface
    
    public LitePackageManagerStub() {
        super(ActivityThread.sPackageManager.get(),"android.content.pm.IPackageManager$Stub");
        originalPackageManager = ActivityThread.sPackageManager.get();
        originalBinder = originalPackageManager.asBinder();
    }

    @Override
    public void injectHook() {
        try {
            
            replaceSystemService("package", this.proxyBinder);
            ActivityThread.sPackageManager.set(this.proxyIInterface);
            
            // 替换 ContextImpl 中的 PackageManager
            Object systemContext = ActivityThread.getSystemContext.call(BClient.mainThread());
            PackageManager packageManager = ContextImpl.mPackageManager.get(systemContext);
            if (packageManager != null) {
                Reflector.on("android.app.ApplicationPackageManager")
                    .field("mPM")
                    .set(packageManager, this.proxyIInterface);
            }
            addMethodHook("getApplicationInfo",new Stub_getApplicationInfo());
            // Log.i(TAG, "★★★★★ Smart Binder Handler installed! ★★★★★");
        } catch (Exception e) {
            Log.e(TAG, "Failed to inject PackageManager hook", e);
            e.printStackTrace();
        }
    }
    static class Stub_getApplicationInfo extends BinderMethodHook{
        @Override
        protected Object beforeHook(Object[] args){
            // Log.i("ABCDD", "AOAAA "+Arrays.toString(args));
            return null;
        }
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }
}