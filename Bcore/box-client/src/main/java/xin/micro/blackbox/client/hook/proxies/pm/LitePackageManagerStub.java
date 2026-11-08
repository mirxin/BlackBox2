package xin.micro.blackbox.client.hook.proxies.pm;

import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.os.IBinder;
import android.os.IInterface;
import android.os.Process;
import android.util.Log;

import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.List;

import mirror.android.app.ActivityThread;
import mirror.android.app.ContextImpl;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderInvocationStubX;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.client.utils.AllFilesAccess;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.utils.Reflector;
import xin.micro.blackbox.utils.compat.BuildCompat;
import xin.micro.blackbox.utils.compat.ParceledListSliceCompat;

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
        super.injectHook();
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
            // 反方向也要还原：uid → 包名。
            //
            // QQ/MSF 收到主进程的 binder 调用后，会用 Binder.getCallingUid() 反查包名来判断
            // “这个调用是不是本应用发的”。真实系统里调用方 uid 是宿主 uid(10205)，查出来是
            // 宿主包名 xin.micro.blackboxa64，于是 MSF 判定非法并丢弃请求：
            //   QLog: MSF_Alive_Log found invalid uid call 10205
            //   QLog: dim.Msf.invaildAppCall ... param_Reason= xin.micro.blackboxa64;
            // 结果所有 SSO 请求（cmd_sec_dispatch_event / trpc.login.ecdh.EcdhService.SsoKeyExchange
            // / cmd_getServerConfig …）都只会在 MSF 服务里超时(code=1013)，
            // KernelECDHServlet 收到空包 → EOFException → QQ 显示无网络。
            addMethodHook("getPackagesForUid", new ReplaceUidWithGuestPackageBinderHook());
            addMethodHook("getNamesForUid", new ReplaceUidWithGuestPackageBinderHook());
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
            // 老 ROM 上「所有文件访问」的权限判定走 IPackageManager.checkPermission /
            // checkUidPermission（R+ 才挪到 IPermissionManager），这里兜一层底。
            addMethodHook("checkPermission", new AllFilesAccessPermissionBinderHook());
            addMethodHook("checkUidPermission", new AllFilesAccessPermissionBinderHook());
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

    /**
     * 「所有文件访问」在旧版 IPackageManager 上的放行。
     *
     * <p>{@code checkPermission(perm, pkg)} 与 {@code checkUidPermission(uid, perm)} 的参数顺序
     * 不同，但权限名唯一，所以扫参数而不是写死下标；命中才返回 GRANTED，其它权限原样透传。</p>
     */
    static class AllFilesAccessPermissionBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (AllFilesAccess.isSupported()
                    && AllFilesAccess.hasManageExternalStoragePermission(args)) {
                return PackageManager.PERMISSION_GRANTED;
            }
            return null;
        }
    }

    /**
     * {@code getPackagesForUid(uid)} / {@code getNamesForUid(uid)} 的“uid → 包名”还原。
     *
     * <p>与 {@link ReplaceFirstPkgBinderHook}（包名 → 宿主包名，好让系统按宿主身份放行）互为反向。
     * 这里处理的是 guest 拿宿主 uid 去反查包名的场景：真实 PackageManager 只知道
     * 10205 → xin.micro.blackboxa64，而 guest 期望看到的是自己的包名。</p>
     *
     * <p>只在本进程真实 uid / 本 guest 的虚拟 uid 上生效，其他 uid（如 system 的 1000）原样透传。</p>
     */
    static class ReplaceUidWithGuestPackageBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length == 0 || !(args[0] instanceof Integer)) {
                return null;
            }
            int uid = (Integer) args[0];
            if (uid != Process.myUid() && uid != BClient.getVUid() && uid != BClient.getUid()) {
                return null;
            }
            String guestPackage = BClient.getVPackageName();
            if (guestPackage == null) {
                return null;
            }
            return new String[]{guestPackage};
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

    private interface Query {
        Object run();
    }

    /**
     * Runs a BPackageManager query, falling back to the real PackageManager when it fails.
     *
     * <p>These hooks used to call straight through, so anything thrown inside the virtual
     * package manager (a dead service, a corrupted record, a bad reply) propagated into whatever
     * the guest was doing - one failure at startup took the whole app down (see the
     * com.netease.androidcrashhandler NPE in {@code CUtil.getVersionName}). Returning null makes
     * the hook a pass-through, so the system service answers for host packages, and for a guest
     * package the caller gets null (the same shape as a missing package) instead of an unrelated
     * crash.</p>
     */
    private static Object queryFailOpen(Query query) {
        try {
            return query.run();
        } catch (Throwable t) {
            Log.w(TAG, "package manager query failed, falling back to the system service", t);
            return null;
        }
    }

    static class GetPackageInfoBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof String) {
                final String packageName = (String) args[0];
                final long flags = flagsOf(args.length > 1 ? args[1] : null);
                // BPackageManager#getPackageInfo already re-attaches any component applicationInfo
                // an older server dropped to keep the reply under the binder limit.
                return queryFailOpen(() -> BPackageManager.get().getPackageInfo(packageName, flags,
                                BClient.getUserId()));
            }
            return null;
        }
    }

    static class GetApplicationInfoBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof String) {
                final String packageName = (String) args[0];
                final long flags = flagsOf(args.length > 1 ? args[1] : null);
                return queryFailOpen(() -> BPackageManager.get().getApplicationInfo(packageName, flags,
                                BClient.getUserId()));
            }
            return null;
        }
    }

    static class GetActivityInfoBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof ComponentName) {
                final ComponentName component = (ComponentName) args[0];
                final long flags = flagsOf(args.length > 1 ? args[1] : null);
                return queryFailOpen(() -> BPackageManager.get().getActivityInfo(component, flags,
                                BClient.getUserId()));
            }
            return null;
        }
    }

    static class GetServiceInfoBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof ComponentName) {
                final ComponentName component = (ComponentName) args[0];
                final long flags = flagsOf(args.length > 1 ? args[1] : null);
                return queryFailOpen(() -> BPackageManager.get().getServiceInfo(component, flags,
                                BClient.getUserId()));
            }
            return null;
        }
    }

    static class GetReceiverInfoBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof ComponentName) {
                final ComponentName component = (ComponentName) args[0];
                final long flags = flagsOf(args.length > 1 ? args[1] : null);
                return queryFailOpen(() -> BPackageManager.get().getReceiverInfo(component, flags,
                                BClient.getUserId()));
            }
            return null;
        }
    }

    static class GetProviderInfoBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof ComponentName) {
                final ComponentName component = (ComponentName) args[0];
                final long flags = flagsOf(args.length > 1 ? args[1] : null);
                return queryFailOpen(() -> BPackageManager.get().getProviderInfo(component, flags,
                                BClient.getUserId()));
            }
            return null;
        }
    }

    static class ResolveIntentBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 1 && args[0] instanceof Intent) {
                final Intent intent = (Intent) args[0];
                final String resolvedType = args[1] instanceof String ? (String) args[1] : null;
                final long flags = flagsOf(args.length > 2 ? args[2] : null);
                return queryFailOpen(() -> BPackageManager.get().resolveIntent(intent, resolvedType,
                        flags, BClient.getUserId()));
            }
            return null;
        }
    }

    static class ResolveContentProviderBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof String) {
                final String name = (String) args[0];
                final long flags = flagsOf(args.length > 1 ? args[1] : null);
                return queryFailOpen(() -> BPackageManager.get().resolveContentProvider(name, flags,
                        BClient.getUserId()));
            }
            return null;
        }
    }

    static class GetInstalledApplicationsBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            final long flags = flagsOf(args != null && args.length > 0 ? args[0] : null);
            return queryFailOpen(() -> ParceledListSliceCompat.create(
                    BPackageManager.get().getInstalledApplications(flags, BClient.getUserId())));
        }
    }

    static class GetInstalledPackagesBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            final long flags = flagsOf(args != null && args.length > 0 ? args[0] : null);
            return queryFailOpen(() -> ParceledListSliceCompat.create(
                    BPackageManager.get().getInstalledPackages(flags, BClient.getUserId())));
        }
    }

    static class QueryContentProvidersBinderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            final long flags = flagsOf(args != null && args.length > 2 ? args[2] : null);
            return queryFailOpen(() -> ParceledListSliceCompat.create(
                    BPackageManager.get().queryContentProviders(
                            BClient.getVProcessName(), Process.myUid(), flags, BClient.getUserId())));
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
