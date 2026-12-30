/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
 package xin.micro.blackbox.client.hook.proxies.pm;

import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.ProviderInfo;
import android.content.pm.ResolveInfo;
import android.os.IBinder;
import android.os.Process;
import android.util.Log;

import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

import mirror.android.content.pm.IPackageManager;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.ConstantHook;
import xin.micro.blackbox.client.hook.HookUtils;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.client.utils.AllFilesAccess;
import xin.micro.blackbox.utils.compat.ParceledListSliceCompat;

// IPackageManager hooks via native binder interception. Virtual-package queries are answered
// from BPackageManager; everything else falls through to the real PMS.
public final class PackageManagerStub {
    private static final String TAG = "PackageManagerStub";
    private static final String DESCRIPTOR = "android.content.pm.IPackageManager";
    private static final Map<String, Method> realMethods = new HashMap<>();
    // Real IPackageManager proxy; rebuilt when the binder instance changes.
    private static volatile IBinder realBinder;
    private static volatile Object realProxy;

    private PackageManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = IPackageManager.TYPE;
        if (interfaceClass == null) {
            Log.w(TAG, "IPackageManager is unavailable; package hooks stay un-installed");
            return;
        }

        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            bindQueryHooks(hooks);
            bindDenialHooks(hooks);
            bindRewriteHooks(hooks);
            bindEnumerationHooks(hooks);
            bindSignatureHooks(hooks);

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // Never break HookManager.init(); package queries just fall back to the real PMS.
            Log.e(TAG, "unable to register the package hooks; package queries stay un-hooked", t);
        }
    }

    private static void bindQueryHooks(Map<String, BinderMethodHook> hooks) {
        hooks.put("getPackageInfo", new PackageInfoHook());
        hooks.put("getPackageInfoVersioned", new VersionedPackageInfoHook());
        hooks.put("getApplicationInfo", new ApplicationInfoHook());
        hooks.put("getActivityInfo", new ComponentInfoHook(ComponentKind.ACTIVITY));
        hooks.put("getServiceInfo", new ComponentInfoHook(ComponentKind.SERVICE));
        hooks.put("getReceiverInfo", new ComponentInfoHook(ComponentKind.RECEIVER));
        hooks.put("getProviderInfo", new ComponentInfoHook(ComponentKind.PROVIDER));
        hooks.put("resolveIntent", new ResolveIntentHook());
        hooks.put("resolveService", new ResolveServiceHook());
        hooks.put("resolveContentProvider", new ResolveContentProviderHook());
        hooks.put("queryContentProviders", new QueryContentProvidersHook());
        hooks.put("getTargetSdkVersion", new TargetSdkVersionHook());
        hooks.put("getPackagesHoldingPermissions", new PackagesHoldingPermissionsHook());
        hooks.put("isPackageAvailable", new VirtualAppAvailableHook());
        hooks.put("canForwardTo", new CanForwardToHook());
        // Virtual packages declare no shared libraries; host/system queries stay real.
        // Lazy empty slice: ParceledListSliceCompat.create may throw at registration on old ROMs.
        hooks.put("getSharedLibraries", new EmptySliceForVirtualHook());
        hooks.put("getDeclaredSharedLibraries", new EmptySliceForVirtualHook());
        // Real PMS doesn't know virtual packages; report them as not stopped/quarantined/suspended.
        hooks.put("isPackageStoppedForUser", new VirtualOnlyHook(Boolean.FALSE));
        hooks.put("isPackageQuarantinedForUser", new VirtualOnlyHook(Boolean.FALSE));
        hooks.put("isPackageSuspendedForUser", new VirtualOnlyHook(Boolean.FALSE));
        hooks.put("getSuspendedPackageAppExtras", new VirtualOnlyHook(null, true));
        hooks.put("getSuspendingPackage", new VirtualOnlyHook(null, true));
    }

    private static void bindDenialHooks(Map<String, BinderMethodHook> hooks) {
        // checkCallerIsSameApp guards: rewriting the package arg to the host passes.
        hooks.put("shouldShowRequestPermissionRationale",
                new ReplaceFirstPkgHook("shouldShowRequestPermissionRationale"));
        hooks.put("canRequestPackageInstalls",
                new ReplaceFirstPkgHook("canRequestPackageInstalls"));
        hooks.put("getPackageGids", new ReplaceFirstPkgHook("getPackageGids"));

        // State-changing calls: never rewrite the target package (would hit the host itself);
        // virtual packages are a no-op.
        hooks.put("setPackageStoppedState", new NoOpForVirtualHook());
        hooks.put("revokeRuntimePermission", new NoOpForVirtualHook());
        hooks.put("setApplicationEnabledSetting", new NoOpForVirtualHook());

        // checkCallerIsSystem / system-only operations: type-correct defaults.
        hooks.put("addPermission", new ConstantHook(Boolean.TRUE));
        hooks.put("addPermissionAsync", new ConstantHook(Boolean.TRUE));
        hooks.put("removePermission", new ConstantHook(null, true));
        hooks.put("performDexOpt", new ConstantHook(Boolean.TRUE));
        hooks.put("performDexOptIfNeeded", new ConstantHook(Boolean.FALSE));
        hooks.put("performDexOptSecondary", new ConstantHook(Boolean.TRUE));
        hooks.put("performDexOptMode", new ConstantHook(Boolean.TRUE));
        hooks.put("addOnPermissionsChangeListener", new ConstantHook(null, true));
        hooks.put("removeOnPermissionsChangeListener", new ConstantHook(null, true));
        hooks.put("notifyDexLoad", new ConstantHook(null, true));
        hooks.put("notifyPackageUse", new ConstantHook(null, true));
        hooks.put("setInstantAppCookie", new ConstantHook(Boolean.FALSE));
        hooks.put("isInstantApp", new ConstantHook(Boolean.FALSE));
        hooks.put("setApplicationCategoryHint", new ConstantHook(null, true));
        hooks.put("setComponentEnabledSetting", new ConstantHook(null, true));
        hooks.put("setComponentEnabledSettings", new ConstantHook(null, true));

        // MANAGE_EXTERNAL_STORAGE checks go through here before Android R (R+ uses IPermissionManager).
        hooks.put("checkPermission", new AllFilesAccessPermissionHook());
        hooks.put("checkUidPermission", new AllFilesAccessPermissionHook());
    }

    private static void bindRewriteHooks(Map<String, BinderMethodHook> hooks) {
        // uid -> package reverse lookups: callers verify the calling uid maps to their own package.
        // getPackagesForUid and getNameForUid return different types and must NOT share a hook.
        hooks.put("getPackagesForUid", new PackagesForUidHook());
        hooks.put("getNameForUid", new NameForUidHook());
        hooks.put("getNamesForUids", new NamesForUidsHook());
        hooks.put("getUidForSharedUser", new VirtualOnlyHook(-1));
        // getFlagsForUid / getPrivateFlagsForUid / isUidPrivileged intentionally not hooked:
        // uid is shared with the host, so answering for it would corrupt host flags.

        // Real PMS returns DEFAULT(0) for unknown virtual packages, which launchers treat as disabled.
        hooks.put("getComponentEnabledSetting", new ComponentEnabledHook());
        hooks.put("getApplicationEnabledSetting", new ApplicationEnabledHook());

        hooks.put("getInstallerPackageName", new InstallerPackageHook());
        hooks.put("getInstallSourceInfo", new InstallSourceInfoHook());
    }

    private static void bindEnumerationHooks(Map<String, BinderMethodHook> hooks) {
        hooks.put("getInstalledPackages", new InstalledListHook(true));
        hooks.put("getInstalledApplications", new InstalledListHook(false));
        hooks.put("getAllPackages", new AllPackagesHook());
        hooks.put("queryIntentActivities",
                new QueryIntentHook("queryIntentActivities", QueryKind.ACTIVITIES));
        hooks.put("queryIntentReceivers",
                new QueryIntentHook("queryIntentReceivers", QueryKind.RECEIVERS));
        hooks.put("queryIntentServices",
                new QueryIntentHook("queryIntentServices", QueryKind.SERVICES));
        hooks.put("queryIntentContentProviders",
                new QueryIntentHook("queryIntentContentProviders", QueryKind.PROVIDERS));
    }

    private static void bindSignatureHooks(Map<String, BinderMethodHook> hooks) {
        // Guest signatures differ from the host's; checkSignatures(guest, guest) must match.
        hooks.put("checkSignatures", new CheckSignaturesHook());
        hooks.put("checkUidSignatures", new CheckUidSignaturesHook());
    }

    // Nested real call: the native re-entry guard routes the same descriptor straight to the system service.
    private static Object callReal(String methodName, Object... args) {
        try {
            return invokeReal(methodName, args);
        } catch (Throwable t) {
            Log.w(TAG, "nested real call " + methodName + " failed", t);
            return null;
        }
    }

    private static Object invokeReal(String methodName, Object[] args) throws Throwable {
        final Object proxy = realPackageManager();
        final Method method = realMethod(methodName, args.length);
        if (proxy == null || method == null) {
            throw new IllegalStateException("no real IPackageManager for " + methodName);
        }
        try {
            return method.invoke(proxy, args);
        } catch (InvocationTargetException e) {
            Throwable cause = e.getCause();
            throw cause != null ? cause : e;
        }
    }

    private static Object realPackageManager() {
        IBinder binder = ServiceManager.getService.call("package");
        if (binder == null) {
            return null;
        }
        if (binder != realBinder) {
            Object proxy = IPackageManager.Stub.asInterface.call(binder);
            if (proxy == null) {
                return null;
            }
            realBinder = binder;
            realProxy = proxy;
        }
        return realProxy;
    }

    private static Method realMethod(String name, int argCount) {
        final String key = name + '@' + argCount;
        synchronized (realMethods) {
            Method cached = realMethods.get(key);
            if (cached != null) {
                return cached;
            }
            Class<?> type = IPackageManager.TYPE;
            if (type == null) {
                return null;
            }
            for (Method method : type.getMethods()) {
                if (method.getName().equals(name) && method.getParameterCount() == argCount) {
                    method.setAccessible(true);
                    realMethods.put(key, method);
                    return method;
                }
            }
            return null;
        }
    }

    private static boolean isOwnUid(Object[] args) {
        if (args == null || args.length == 0 || !(args[0] instanceof Integer)) {
            return false;
        }
        int uid = (Integer) args[0];
        return uid == Process.myUid() || uid == BClient.getVuid();
    }

    private static boolean mentionsVirtualPackage(Object[] args) {
        if (args == null) {
            return false;
        }
        for (Object arg : args) {
            if (arg instanceof String) {
                if (HookUtils.isVirtualPackage((String) arg)) {
                    return true;
                }
            } else if (arg instanceof ComponentName) {
                if (HookUtils.isVirtualPackage(((ComponentName) arg).getPackageName())) {
                    return true;
                }
            }
        }
        return false;
    }

    private static int firstInstalledIndex(Object[] args) {
        if (args == null) {
            return -1;
        }
        for (int i = 0; i < args.length; i++) {
            if (args[i] instanceof String
                    && BPackageManager.get().isInstalled((String) args[i], BClient.getUserId())) {
                return i;
            }
        }
        return -1;
    }

    private static Object argAt(Object[] args, int index) {
        return args != null && index >= 0 && index < args.length ? args[index] : null;
    }

    private static String firstString(Object[] args) {
        if (args == null) {
            return null;
        }
        for (Object arg : args) {
            if (arg instanceof String && !((String) arg).isEmpty()) {
                return (String) arg;
            }
        }
        return null;
    }

    private static Intent firstIntent(Object[] args) {
        if (args == null) {
            return null;
        }
        for (Object arg : args) {
            if (arg instanceof Intent) {
                return (Intent) arg;
            }
        }
        return null;
    }

    private static long flagsOf(Object arg) {
        if (arg instanceof Long) {
            return (Long) arg;
        }
        if (arg instanceof Integer) {
            return ((Integer) arg).longValue();
        }
        return 0L;
    }

    private static int intOf(Object arg, int fallback) {
        return arg instanceof Integer ? (Integer) arg : fallback;
    }

    private static String versionedPackageName(Object versioned) {
        try {
            Object name = versioned.getClass().getMethod("getPackageName").invoke(versioned);
            return name instanceof String ? (String) name : null;
        } catch (Throwable ignored) {
            return null;
        }
    }

    private static long versionedPackageVersionCode(Object versioned) {
        try {
            Object code = versioned.getClass().getMethod("getLongVersionCode").invoke(versioned);
            if (code instanceof Long) {
                return (Long) code;
            }
            return -1L;
        } catch (Throwable ignored) {
            return -1L;
        }
    }

    private static List<PackageInfo> virtualPackages(long flags) {
        List<PackageInfo> list = BPackageManager.get().getInstalledPackages(flags,
                BClient.getUserId());
        return list != null ? list : Collections.<PackageInfo>emptyList();
    }

    private static List<ApplicationInfo> virtualApplications(long flags) {
        List<ApplicationInfo> list = BPackageManager.get().getInstalledApplications(flags,
                BClient.getUserId());
        return list != null ? list : Collections.<ApplicationInfo>emptyList();
    }

    @SuppressWarnings("unchecked")
    private static List<Object> asObjectList(Object result) {
        if (result instanceof List) {
            return (List<Object>) result;
        }
        List<?> unwrapped = ParceledListSliceCompat.getList(result);
        if (unwrapped != null) {
            return (List<Object>) unwrapped;
        }
        return Collections.emptyList();
    }

    @SuppressWarnings("unchecked")
    private static List<ResolveInfo> toResolveInfoList(Object result) {
        if (result instanceof List) {
            return (List<ResolveInfo>) result;
        }
        List<?> unwrapped = ParceledListSliceCompat.getList(result);
        if (unwrapped != null) {
            return (List<ResolveInfo>) unwrapped;
        }
        return null;
    }

    private static String packageNameOf(Object item) {
        if (item instanceof PackageInfo) {
            return ((PackageInfo) item).packageName;
        }
        if (item instanceof ApplicationInfo) {
            return ((ApplicationInfo) item).packageName;
        }
        return null;
    }

    private static String componentKey(ResolveInfo info) {
        if (info == null) {
            return null;
        }
        if (info.activityInfo != null) {
            return info.activityInfo.packageName + '/' + info.activityInfo.name;
        }
        if (info.serviceInfo != null) {
            return info.serviceInfo.packageName + '/' + info.serviceInfo.name;
        }
        if (info.providerInfo != null) {
            return info.providerInfo.packageName + '/' + info.providerInfo.name;
        }
        return null;
    }

    private static boolean holdsAll(PackageInfo info, String[] permissions) {
        if (permissions == null || permissions.length == 0) {
            return true;
        }
        if (info.requestedPermissions == null) {
            return false;
        }
        Set<String> requested = new LinkedHashSet<>();
        Collections.addAll(requested, info.requestedPermissions);
        for (String permission : permissions) {
            if (permission != null && !requested.contains(permission)) {
                return false;
            }
        }
        return true;
    }

    enum ComponentKind {
        ACTIVITY, SERVICE, RECEIVER, PROVIDER
    }

    enum QueryKind {
        ACTIVITIES, RECEIVERS, SERVICES, PROVIDERS
    }

    // Applies the fixed result only when a virtual package is mentioned; host/system args pass through.
    // beforeHook/returnsNullResult run back-to-back on the same thread; ThreadLocal carries the hit.
    static final class VirtualOnlyHook extends BinderMethodHook {

        private final Object value;
        private final boolean interceptNull;
        private final ThreadLocal<Boolean> intercepted = new ThreadLocal<>();

        VirtualOnlyHook(Object result) {
            this(result, false);
        }

        VirtualOnlyHook(Object result, boolean interceptNull) {
            this.value = result;
            this.interceptNull = interceptNull;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            boolean hit = mentionsVirtualPackage(args);
            if (value != null) {
                // The base class skips returnsNullResult() for real values; keep the flag clean.
                intercepted.remove();
                return hit ? value : null;
            }
            intercepted.set(hit);
            return null;
        }

        @Override
        protected boolean returnsNullResult() {
            Boolean hit = intercepted.get();
            intercepted.remove();
            return Boolean.TRUE.equals(hit) && interceptNull;
        }
    }

    // State-changing call: a virtual package is a local no-op; other packages pass through.
    static final class NoOpForVirtualHook extends BinderMethodHook {

        private final ThreadLocal<Boolean> intercepted = new ThreadLocal<>();

        @Override
        protected Object beforeHook(Object[] args) {
            boolean intercept = mentionsVirtualPackage(args);
            intercepted.set(intercept);
            return null;
        }

        @Override
        protected boolean returnsNullResult() {
            Boolean intercepted = this.intercepted.get();
            this.intercepted.remove();
            return Boolean.TRUE.equals(intercepted);
        }
    }

    // Rewrites the first installed package arg to the host (using real PMS, not NativeCalls).
    static final class ReplaceFirstPkgHook extends BinderMethodHook {

        private final String methodName;

        ReplaceFirstPkgHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            final int index = firstInstalledIndex(args);
            if (index < 0) {
                return null;
            }
            final String host = ClientCore.getInstance().getHostPackageName();
            if (host == null) {
                return null;
            }
            final Object[] rewritten = args.clone();
            rewritten[index] = host;
            return callReal(methodName, rewritten);
        }
    }

    static final class AllFilesAccessPermissionHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (AllFilesAccess.isSupported()
                    && AllFilesAccess.hasManageExternalStoragePermission(args)) {
                return PackageManager.PERMISSION_GRANTED;
            }
            return null;
        }
    }

    static final class VirtualAppAvailableHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String pkg = firstString(args);
            if (pkg != null && HookUtils.isVirtualPackage(pkg)) {
                return Boolean.TRUE;
            }
            return null;
        }
    }

    static final class CanForwardToHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 3
                    && args[2] instanceof Integer && args[3] instanceof Integer) {
                return (int) args[2] == (int) args[3];
            }
            return null;
        }
    }

    static final class PackageInfoHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String packageName = firstString(args);
            if (packageName == null || !HookUtils.isVirtualPackage(packageName)) {
                return null;
            }
            long flags = flagsOf(argAt(args, 1));
            return BPackageManager.get().getPackageInfo(packageName, flags, BClient.getUserId());
        }
    }

    // getPackageInfoVersioned(VersionedPackage, int, int): Android 14+ getPackageInfo path.
    static final class VersionedPackageInfoHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length == 0 || args[0] == null) {
                return null;
            }
            String packageName = versionedPackageName(args[0]);
            if (packageName == null || !HookUtils.isVirtualPackage(packageName)) {
                return null;
            }
            long flags = flagsOf(argAt(args, 1));
            PackageInfo info = BPackageManager.get().getPackageInfo(packageName, flags,
                    BClient.getUserId());
            if (info == null) {
                return null;
            }
            // Version mismatch answers null, same as the real PMS.
            long requested = versionedPackageVersionCode(args[0]);
            if (requested >= 0 && info.getLongVersionCode() != requested) {
                return null;
            }
            return info;
        }
    }

    static final class ApplicationInfoHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String packageName = firstString(args);
            if (packageName == null || !HookUtils.isVirtualPackage(packageName)) {
                return null;
            }
            long flags = flagsOf(argAt(args, 1));
            return BPackageManager.get().getApplicationInfo(packageName, flags,
                    BClient.getUserId());
        }
    }

    static final class ComponentInfoHook extends BinderMethodHook {
        private final ComponentKind kind;

        ComponentInfoHook(ComponentKind kind) {
            this.kind = kind;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            ComponentName component = HookUtils.firstComponent(args);
            if (component == null || !HookUtils.isVirtualPackage(component.getPackageName())) {
                return null;
            }
            long flags = flagsOf(argAt(args, 1));
            return query(component, flags);
        }

        private Object query(ComponentName component, long flags) {
            BPackageManager pm = BPackageManager.get();
            int userId = BClient.getUserId();
            switch (kind) {
                case ACTIVITY:
                    return pm.getActivityInfo(component, flags, userId);
                case SERVICE:
                    return pm.getServiceInfo(component, flags, userId);
                case RECEIVER:
                    return pm.getReceiverInfo(component, flags, userId);
                case PROVIDER:
                    return pm.getProviderInfo(component, flags, userId);
                default:
                    return null;
            }
        }
    }

    static final class ResolveIntentHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            Intent intent = firstIntent(args);
            if (intent == null) {
                return null;
            }
            String resolvedType = argAt(args, 1) instanceof String ? (String) args[1] : null;
            long flags = flagsOf(argAt(args, 2));
            return BPackageManager.get().resolveIntent(intent, resolvedType, flags,
                    BClient.getUserId());
        }
    }

    static final class ResolveServiceHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            Intent intent = firstIntent(args);
            if (intent == null) {
                return null;
            }
            String resolvedType = argAt(args, 1) instanceof String ? (String) args[1] : null;
            long flags = flagsOf(argAt(args, 2));
            return BPackageManager.get().resolveService(intent, flags, resolvedType,
                    BClient.getUserId());
        }
    }

    static final class ResolveContentProviderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String authority = firstString(args);
            if (authority == null) {
                return null;
            }
            long flags = flagsOf(argAt(args, 1));
            return BPackageManager.get().resolveContentProvider(authority, flags,
                    BClient.getUserId());
        }
    }

    // queryContentProviders(processName, uid, flags, metaDataKey): real PMS knows nothing about guests.
    static final class QueryContentProvidersHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            long flags = flagsOf(argAt(args, 2));
            List<ProviderInfo> providers = BPackageManager.get().queryContentProviders(
                    BClient.getVProcessName(), Process.myUid(), flags, BClient.getUserId());
            if (providers == null) {
                return null;
            }
            return ParceledListSliceCompat.create(providers);
        }
    }

    static final class TargetSdkVersionHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String packageName = firstString(args);
            if (packageName == null || !HookUtils.isVirtualPackage(packageName)) {
                return null;
            }
            ApplicationInfo info = BPackageManager.get().getApplicationInfo(packageName, 0,
                    BClient.getUserId());
            return info != null ? info.targetSdkVersion : 0;
        }
    }

    static final class PackagesHoldingPermissionsHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length == 0 || !(args[0] instanceof String[])) {
                return null;
            }
            String[] permissions = (String[]) args[0];
            long flags = flagsOf(argAt(args, 1));
            List<PackageInfo> holding = new ArrayList<>();
            for (PackageInfo info : virtualPackages(flags)) {
                if (info != null && holdsAll(info, permissions)) {
                    holding.add(info);
                }
            }
            if (holding.isEmpty()) {
                return null;
            }
            return ParceledListSliceCompat.create(holding);
        }
    }

    // getPackagesForUid(uid): the host package is included so callers that look it up find a real package.
    static final class PackagesForUidHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (!isOwnUid(args)) {
                return null;
            }
            String guest = BClient.getVPackageName();
            if (guest == null) {
                return null;
            }
            String host = ClientCore.getInstance().getHostPackageName();
            if (host == null || host.equals(guest)) {
                return new String[]{guest};
            }
            return new String[]{guest, host};
        }
    }

    // getNameForUid(uid): returns a single String.
    static final class NameForUidHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (!isOwnUid(args)) {
                return null;
            }
            return BClient.getVPackageName();
        }
    }

    // getNamesForUids(int[] uids): per-entry mapping, other uids left null.
    static final class NamesForUidsHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length == 0 || !(args[0] instanceof int[])) {
                return null;
            }
            int[] uids = (int[]) args[0];
            String guest = BClient.getVPackageName();
            if (guest == null || uids.length == 0) {
                return null;
            }
            int ownUid = Process.myUid();
            int vuid = BClient.getVuid();
            boolean touched = false;
            String[] names = new String[uids.length];
            for (int i = 0; i < uids.length; i++) {
                if (uids[i] == ownUid || uids[i] == vuid) {
                    names[i] = guest;
                    touched = true;
                }
            }
            return touched ? names : null;
        }
    }

    static final class ComponentEnabledHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            ComponentName component = HookUtils.firstComponent(args);
            if (component == null || !HookUtils.isVirtualPackage(component.getPackageName())) {
                return null;
            }
            return PackageManager.COMPONENT_ENABLED_STATE_ENABLED;
        }
    }

    static final class ApplicationEnabledHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String packageName = firstString(args);
            if (packageName == null || !HookUtils.isVirtualPackage(packageName)) {
                return null;
            }
            return PackageManager.COMPONENT_ENABLED_STATE_ENABLED;
        }
    }

    // getInstallerPackageName(packageName): only virtual packages answer "com.android.vending".
    static final class InstallerPackageHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String packageName = firstString(args);
            if (packageName == null || !HookUtils.isVirtualPackage(packageName)) {
                return null;
            }
            return "com.android.vending";
        }
    }

    static final class InstallSourceInfoHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String packageName = firstString(args);
            if (packageName == null || !HookUtils.isVirtualPackage(packageName)) {
                return null;
            }
            return null;
        }

        @Override
        protected boolean returnsNullResult() {
            // null is the answer for virtual packages; claim it or the real PMS throws NameNotFound.
            return true;
        }
    }

    // getInstalledPackages / getInstalledApplications: merge virtual and real lists, dedup by package.
    // The real half is fetched via callReal (equivalent to the old afterHook).
    static final class InstalledListHook extends BinderMethodHook {
        private final boolean packages;

        InstalledListHook(boolean packages) {
            this.packages = packages;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            long flags = flagsOf(argAt(args, 0));
            int userId = intOf(argAt(args, 1), BClient.getUserId());
            List<?> virtual = packages ? virtualPackages(flags) : virtualApplications(flags);
            if (virtual.isEmpty()) {
                return null;
            }
            // AIDL flags is int (not long): pass an int to the real method.
            Object real = callReal(packages ? "getInstalledPackages" : "getInstalledApplications",
                    (int) flags, userId);
            List<Object> merged = new ArrayList<>(virtual.size() + 8);
            Set<String> seen = new LinkedHashSet<>();
            for (Object item : virtual) {
                String name = packageNameOf(item);
                if (name != null && seen.add(name)) {
                    merged.add(item);
                }
            }
            for (Object item : asObjectList(real)) {
                String name = packageNameOf(item);
                if (name != null && seen.add(name)) {
                    merged.add(item);
                }
            }
            return ParceledListSliceCompat.create(merged);
        }
    }

    static final class AllPackagesHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            List<String> virtual = new ArrayList<>();
            for (PackageInfo info : virtualPackages(0)) {
                if (info != null && info.packageName != null) {
                    virtual.add(info.packageName);
                }
            }
            if (virtual.isEmpty()) {
                return null;
            }
            Set<String> merged = new LinkedHashSet<>(virtual);
            Object real = callReal("getAllPackages");
            if (real instanceof List) {
                for (Object item : (List<?>) real) {
                    if (item instanceof String) {
                        merged.add((String) item);
                    }
                }
            }
            return new ArrayList<>(merged);
        }
    }

    // queryIntent*: merge virtual results with the real services, dedup by component key.
    static final class QueryIntentHook extends BinderMethodHook {
        private final String methodName;
        private final QueryKind kind;

        QueryIntentHook(String methodName, QueryKind kind) {
            this.methodName = methodName;
            this.kind = kind;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            Intent intent = firstIntent(args);
            if (intent == null) {
                return null;
            }
            String resolvedType = argAt(args, 1) instanceof String ? (String) args[1] : null;
            long flags = flagsOf(argAt(args, 2));
            int userId = intOf(argAt(args, 3), BClient.getUserId());
            List<ResolveInfo> virtual = queryVirtual(intent, resolvedType, flags);
            if (virtual == null || virtual.isEmpty()) {
                return null;
            }
            Object real = callReal(methodName, intent, resolvedType, (int) flags, userId);
            List<ResolveInfo> merged = new ArrayList<>(virtual);
            Set<String> seen = new LinkedHashSet<>();
            for (ResolveInfo info : virtual) {
                String key = componentKey(info);
                if (key != null) {
                    seen.add(key);
                }
            }
            List<ResolveInfo> actual = toResolveInfoList(real);
            if (actual != null) {
                for (ResolveInfo info : actual) {
                    String key = componentKey(info);
                    if (key != null && !seen.add(key)) {
                        continue;
                    }
                    merged.add(info);
                }
            }
            return ParceledListSliceCompat.create(merged);
        }

        private List<ResolveInfo> queryVirtual(Intent intent, String resolvedType, long flags) {
            BPackageManager pm = BPackageManager.get();
            int userId = BClient.getUserId();
            switch (kind) {
                case ACTIVITIES:
                    return pm.queryIntentActivities(intent, flags, resolvedType, userId);
                case RECEIVERS:
                    return pm.queryBroadcastReceivers(intent, flags, resolvedType, userId);
                case SERVICES:
                    return pm.queryIntentServices(intent, flags, resolvedType, userId);
                case PROVIDERS:
                    List<ProviderInfo> providers = pm.queryContentProviders(
                            BClient.getVProcessName(), Process.myUid(), flags, userId);
                    if (providers == null) {
                        return null;
                    }
                    List<ResolveInfo> resolved = new ArrayList<>(providers.size());
                    for (ProviderInfo info : providers) {
                        ResolveInfo ri = new ResolveInfo();
                        ri.providerInfo = info;
                        resolved.add(ri);
                    }
                    return resolved;
                default:
                    return null;
            }
        }
    }

    static final class CheckSignaturesHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String pkg1 = argAt(args, 0) instanceof String ? (String) args[0] : null;
            String pkg2 = argAt(args, 1) instanceof String ? (String) args[1] : null;
            if (pkg1 == null || pkg2 == null) {
                return null;
            }
            if (pkg1.equals(pkg2) && HookUtils.isVirtualPackage(pkg1)) {
                return PackageManager.SIGNATURE_MATCH;
            }
            return null;
        }
    }

    // checkUidSignatures(uid1, uid2): guest and host share uid; only a virtual uid pair needs handling.
    static final class CheckUidSignaturesHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length < 2
                    || !(args[0] instanceof Integer) || !(args[1] instanceof Integer)) {
                return null;
            }
            int uid1 = (Integer) args[0];
            int uid2 = (Integer) args[1];
            if (uid1 == uid2 && uid1 == BClient.getVuid()) {
                return PackageManager.SIGNATURE_MATCH;
            }
            return null;
        }
    }

    // Empty shared-library list for virtual packages; built lazily because ParceledListSliceCompat.create
    // can throw at registration on old ROMs.
    static final class EmptySliceForVirtualHook extends BinderMethodHook {

        @Override
        protected Object beforeHook(Object[] args) {
            if (!mentionsVirtualPackage(args)) {
                return null;
            }
            try {
                return ParceledListSliceCompat.create(Collections.emptyList());
            } catch (Throwable t) {
                Log.w(TAG, "cannot build an empty ParceledListSlice, forward instead", t);
                return null;
            }
        }
    }
}
