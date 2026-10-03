package xin.micro.blackbox.client.hook.proxies.pm;

import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.ProviderInfo;
import android.content.pm.ResolveInfo;
import android.content.pm.ServiceInfo;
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
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Arrays;

import mirror.android.app.ActivityThread;
import mirror.android.app.ContextImpl;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.compat.BuildCompat;
import xin.micro.blackbox.utils.compat.ParceledListSliceCompat;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.utils.Reflector;
import xin.micro.blackbox.client.hook.base.BinderInvocationStubX;
import xin.micro.blackbox.client.hook.base.BinderMethodHook;

// ... 其他 import

public class LitePackageManagerStub extends BinderInvocationStubX {
    public static final String TAG = "PackageManagerStub";

    private IInterface originalPackageManager;

    /** The un-hooked {@code IPackageManager}, captured before BlackBox replaces it. */
    private static IInterface sOriginalPackageManager;

    public static IInterface getOriginalPackageManager() {
        return sOriginalPackageManager;
    }
    private IBinder originalBinder;
    // 继承字段 IBinder proxyBinder, IInterface proxyIInterface
    
    public LitePackageManagerStub() {
        super(ActivityThread.sPackageManager.get(),"android.content.pm.IPackageManager$Stub");
        originalPackageManager = ActivityThread.sPackageManager.get();
        originalBinder = originalPackageManager.asBinder();
        sOriginalPackageManager = originalPackageManager;
    }

    @Override
    public void injectHook() {
        try {
            
            replaceSystemService("package", getMarshallingBinder());
            ActivityThread.sPackageManager.set(this.proxyIInterface);
            
            // 替换 ContextImpl 中的 PackageManager
            Object systemContext = ActivityThread.getSystemContext.call(BClient.mainThread());
            PackageManager packageManager = ContextImpl.mPackageManager.get(systemContext);
            if (packageManager != null) {
                Reflector.on("android.app.ApplicationPackageManager")
                    .field("mPM")
                    .set(packageManager, this.proxyIInterface);
            }
            // Ported from VirtualBox pm/MethodProxies via BlackBox's (unregistered)
            // BPackageManager-backed PackageManagerStub: virtual packages are answered locally,
            // everything else falls through to the original PM (unchanged behaviour).
            addMethodHook("getPackageInfo", new GetPackageInfoBinderHook());
            addMethodHook("getApplicationInfo", new GetApplicationInfoBinderHook());
            addMethodHook("getActivityInfo", new GetActivityInfoBinderHook());
            addMethodHook("getServiceInfo", new GetServiceInfoBinderHook());
            addMethodHook("getReceiverInfo", new GetReceiverInfoBinderHook());
            addMethodHook("getProviderInfo", new GetProviderInfoBinderHook());
            addMethodHook("resolveIntent", new ResolveIntentBinderHook());
            addMethodHook("resolveContentProvider", new ResolveContentProviderBinderHook());
            addMethodHook("getInstalledApplications", new GetInstalledApplicationsBinderHook());
            addMethodHook("getInstalledPackages", new GetInstalledPackagesBinderHook());
            addMethodHook("queryContentProviders", new QueryContentProvidersBinderHook());
            addMethodHook("setComponentEnabledSetting", new ConstantBinderHook(0));
            addMethodHook("getPackageUid", new ReplaceFirstPkgBinderHook());
            // Ported from VirtualBox pm/MethodProxies query hooks: merge the vapp's own results
            // with the host's so a vapp can resolve its own components (and still see real ones).
            addMethodHook("queryIntentActivities", new QueryIntentBinderHook(false));
            addMethodHook("queryIntentReceivers", new QueryIntentBinderHook(true));
            addMethodHook("resolveService", new ResolveServiceBinderHook());
            // Ported from VirtualBox PackageManagerStub (MethodProxies): the safe, non-VPackageManager hooks.
            addMethodHook("addPermission", new ConstantBinderHook(Boolean.TRUE));
            addMethodHook("addPermissionAsync", new ConstantBinderHook(Boolean.TRUE));
            addMethodHook("performDexOpt", new ConstantBinderHook(Boolean.TRUE));
            addMethodHook("performDexOptIfNeeded", new ConstantBinderHook(Boolean.FALSE));
            addMethodHook("performDexOptSecondary", new ConstantBinderHook(Boolean.TRUE));
            addMethodHook("addOnPermissionsChangeListener", new ConstantBinderHook(0));
            addMethodHook("removeOnPermissionsChangeListener", new ConstantBinderHook(0));
            addMethodHook("shouldShowRequestPermissionRationale", new ReplaceFirstPkgBinderHook());
            // Ported from VirtualBox pm/MethodProxies (entries that need no VPackageManager).
            addMethodHook("getInstallerPackageName", new ConstantBinderHook("com.android.vending"));
            addMethodHook("isPackageAvailable", new VirtualAppAvailableBinderHook());
            addMethodHook("getPackageGids", new ReplaceFirstPkgBinderHook());
            addMethodHook("revokeRuntimePermission", new ReplaceFirstPkgBinderHook());
            addMethodHook("setPackageStoppedState", new ReplaceFirstPkgBinderHook());
            addMethodHook("canRequestPackageInstalls", new ReplaceFirstPkgBinderHook());
            addMethodHook("canForwardTo", new CanForwardToBinderHook());
            if (BuildCompat.isOreo()) {
                addMethodHook("notifyDexLoad", new ConstantBinderHook(0));
                addMethodHook("notifyPackageUse", new ConstantBinderHook(0));
                addMethodHook("setInstantAppCookie", new ConstantBinderHook(Boolean.FALSE));
                addMethodHook("isInstantApp", new ConstantBinderHook(Boolean.FALSE));
            }
            // Log.i(TAG, "★★★★★ Smart Binder Handler installed! ★★★★★");
        } catch (Exception e) {
            Log.e(TAG, "Failed to inject PackageManager hook", e);
            e.printStackTrace();
        }
    }
    @Override
    public boolean isBadEnv() {
        return false;
    }

    /** Returns a fixed result without touching the original PM (VirtualBox ResultStaticMethodProxy). */
    static class ConstantBinderHook extends BinderMethodHook {
        private final Object mResult;

        ConstantBinderHook(Object result) {
            this.mResult = result;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            return mResult;
        }
    }

    /** Rewrites the first installed-package argument (VirtualBox ReplaceCallingPkgMethodProxy). */
    static class ReplaceFirstPkgBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceFirstAppPkg(args);
            return null;
        }
    }

    /** VirtualBox {@code MethodProxies.IsPackageAvailable}: virtual apps are always available. */
    static class VirtualAppAvailableBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof String) {
                String pkg = (String) args[0];
                if (BPackageManager.get().isInstalled(pkg, BClient.getUserId())) {
                    return Boolean.TRUE;
                }
            }
            return null;
        }
    }

    /** VirtualBox {@code MethodProxies.CanForwardTo}: only same-user forwarding is allowed. */
    static class CanForwardToBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 3
                    && args[2] instanceof Integer && args[3] instanceof Integer) {
                return (int) args[2] == (int) args[3];
            }
            return null;
        }
    }

    // ---- BPackageManager-backed query hooks (ported from PackageManagerStub / VirtualBox) ----

    private static long flagsOf(Object arg) {
        if (arg instanceof Long) {
            return (Long) arg;
        }
        if (arg instanceof Integer) {
            return ((Integer) arg).longValue();
        }
        return 0L;
    }

    static class GetPackageInfoBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof String) {
                // BPackageManager#getPackageInfo already re-attaches the component
                // applicationInfo that the server dropped to keep the reply under the binder limit.
                return BPackageManager.get().getPackageInfo((String) args[0],
                        flagsOf(args.length > 1 ? args[1] : null), BClient.getUserId());
            }
            return null;
        }
    }

    static class GetApplicationInfoBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof String) {
                return BPackageManager.get().getApplicationInfo((String) args[0],
                        flagsOf(args.length > 1 ? args[1] : null), BClient.getUserId());
            }
            return null;
        }
    }

    static class GetActivityInfoBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof ComponentName) {
                return BPackageManager.get().getActivityInfo((ComponentName) args[0],
                        flagsOf(args.length > 1 ? args[1] : null), BClient.getUserId());
            }
            return null;
        }
    }

    static class GetServiceInfoBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof ComponentName) {
                return BPackageManager.get().getServiceInfo((ComponentName) args[0],
                        flagsOf(args.length > 1 ? args[1] : null), BClient.getUserId());
            }
            return null;
        }
    }

    static class GetReceiverInfoBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof ComponentName) {
                return BPackageManager.get().getReceiverInfo((ComponentName) args[0],
                        flagsOf(args.length > 1 ? args[1] : null), BClient.getUserId());
            }
            return null;
        }
    }

    static class GetProviderInfoBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof ComponentName) {
                return BPackageManager.get().getProviderInfo((ComponentName) args[0],
                        flagsOf(args.length > 1 ? args[1] : null), BClient.getUserId());
            }
            return null;
        }
    }

    static class ResolveIntentBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 1 && args[0] instanceof Intent) {
                String resolvedType = args[1] instanceof String ? (String) args[1] : null;
                return BPackageManager.get().resolveIntent((Intent) args[0], resolvedType,
                        flagsOf(args.length > 2 ? args[2] : null), BClient.getUserId());
            }
            return null;
        }
    }

    static class ResolveContentProviderBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof String) {
                return BPackageManager.get().resolveContentProvider((String) args[0],
                        flagsOf(args.length > 1 ? args[1] : null), BClient.getUserId());
            }
            return null;
        }
    }

    static class GetInstalledApplicationsBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            long flags = flagsOf(args != null && args.length > 0 ? args[0] : null);
            return ParceledListSliceCompat.create(
                    BPackageManager.get().getInstalledApplications(flags, BClient.getUserId()));
        }
    }

    static class GetInstalledPackagesBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            long flags = flagsOf(args != null && args.length > 0 ? args[0] : null);
            return ParceledListSliceCompat.create(
                    BPackageManager.get().getInstalledPackages(flags, BClient.getUserId()));
        }
    }

    static class QueryContentProvidersBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            long flags = flagsOf(args != null && args.length > 2 ? args[2] : null);
            return ParceledListSliceCompat.create(BPackageManager.get().queryContentProviders(
                    BClient.getVProcessName(), Process.myUid(), flags, BClient.getUserId()));
        }
    }

    /** Merges BPackageManager results with the real AMS result (VirtualBox queryIntent*). */
    static class QueryIntentBinderHook extends BinderMethodHook {
        private final boolean mReceivers;
        private final ThreadLocal<Object[]> mArgs = new ThreadLocal<>();

        QueryIntentBinderHook(boolean receivers) {
            this.mReceivers = receivers;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            mArgs.set(args);
            return null;
        }

        @Override
        protected Object afterHook(Object result, Method method) {
            Object[] args = mArgs.get();
            mArgs.remove();
            if (args == null || args.length < 3 || !(args[0] instanceof Intent)) {
                return result;
            }
            try {
                Intent intent = (Intent) args[0];
                String resolvedType = args[1] instanceof String ? (String) args[1] : null;
                long flags = flagsOf(args[2]);
                List<ResolveInfo> merged = mReceivers
                        ? BPackageManager.get().queryBroadcastReceivers(intent, flags, resolvedType, BClient.getUserId())
                        : BPackageManager.get().queryIntentActivities(intent, flags, resolvedType, BClient.getUserId());
                if (merged == null) {
                    merged = new ArrayList<>();
                }
                List<ResolveInfo> host = toResolveInfoList(result);
                if (host != null) {
                    merged.addAll(host);
                }
                boolean slice = ParceledListSliceCompat.isReturnParceledListSlice(method)
                        || ParceledListSliceCompat.isParceledListSlice(result);
                return slice ? ParceledListSliceCompat.create(merged) : merged;
            } catch (Throwable t) {
                return result;
            }
        }
    }

    /** VirtualBox {@code pm/MethodProxies.ResolveService}. */
    static class ResolveServiceBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length >= 3 && args[0] instanceof Intent) {
                String resolvedType = args[1] instanceof String ? (String) args[1] : null;
                return BPackageManager.get().resolveService((Intent) args[0], flagsOf(args[2]),
                        resolvedType, BClient.getUserId());
            }
            return null;
        }
    }

    @SuppressWarnings("unchecked")
    private static List<ResolveInfo> toResolveInfoList(Object result) {
        if (result instanceof List) {
            return (List<ResolveInfo>) result;
        }
        if (ParceledListSliceCompat.isParceledListSlice(result)) {
            try {
                return (List<ResolveInfo>) mirror.android.content.pm.ParceledListSlice.getList.call(result);
            } catch (Throwable ignored) {
                // fall through
            }
        }
        return null;
    }
}
