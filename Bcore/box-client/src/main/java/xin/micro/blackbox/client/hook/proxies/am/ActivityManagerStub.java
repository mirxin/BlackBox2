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
package xin.micro.blackbox.client.hook.proxies.am;

import static android.content.pm.PackageManager.GET_META_DATA;

import android.app.ActivityManager;
import android.app.IServiceConnection;
import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ProviderInfo;
import android.content.pm.ResolveInfo;
import android.net.Uri;
import android.os.IBinder;
import android.os.IInterface;
import android.os.Process;
import android.util.Log;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

import mirror.android.content.ContentProviderNative;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.AidlParcelCodec;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.ConstantHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.ReplaceFirstPkgHook;
import xin.micro.blackbox.client.hook.ReplacePkgHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.hook.delegate.ContentProviderDelegate;
import xin.micro.blackbox.client.hook.delegate.ServiceConnectionStubX;
import xin.micro.blackbox.client.hook.env.ClientSystemEnv;
import xin.micro.blackbox.client.hook.provider.FileProviderHandler;
import xin.micro.blackbox.client.hook.proxies.context.providers.ContentProviderStub;
import xin.micro.blackbox.client.managers.BActivityManager;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.client.stub.StubActivity;
import xin.micro.blackbox.client.utils.AllFilesAccess;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.entity.ClientConfig;
import xin.micro.blackbox.entity.am.RunningAppProcessInfo;
import xin.micro.blackbox.share.StubManifest;
import xin.micro.blackbox.utils.ComponentUtils;
import xin.micro.blackbox.utils.Reflector;
import xin.micro.blackbox.utils.compat.BuildCompat;

/** Hooks for IActivityManager ("activity"); old-ROM method names are kept on purpose for minSdk 23. */
public final class ActivityManagerStub {
    public static final String TAG = "ActivityManagerStub";

    private static final String DESCRIPTOR = "android.app.IActivityManager";
    private static final String SERVICE = "activity";

    private ActivityManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; activity hooks stay un-installed");
            return;
        }
        try {
            NativeBinderRegistry.register(new NativeBinderRegistry.Interface(
                    DESCRIPTOR, interfaceClass, buildHooks(), buildOutParams()));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register the activity hooks", t);
        }
    }

    private static Map<String, BinderMethodHook> buildHooks() {
        final Map<String, BinderMethodHook> hooks = new HashMap<>();

        // Memory / processes (out params: see buildOutParams)
        hooks.put("getMemoryInfo", new GetMemoryInfo());
        hooks.put("getMyMemoryState", new GetMyMemoryState());
        hooks.put("getRunningAppProcesses", new GetRunningAppProcesses());

        // ContentProvider
        hooks.put("getContentProvider", new GetContentProvider());

        // Service
        hooks.put("startService", new StartService());
        hooks.put("stopService", new StopService());
        hooks.put("bindService", new BindService("bindService", false));
        hooks.put("bindIsolatedService", new BindService("bindIsolatedService", true));
        hooks.put("bindServiceInstance", new BindService("bindServiceInstance", true));
        hooks.put("unbindService", new UnbindService());
        hooks.put("publishService", new ForwardHook("publishService"));
        hooks.put("peekService", new PeekService());

        // IntentSender
        hooks.put("getIntentSender", new GetIntentSender("getIntentSender"));
        hooks.put("getIntentSenderWithFeature", new GetIntentSender("getIntentSenderWithFeature"));
        hooks.put("sendIntentSender", new ConstantHook(0));
        hooks.put("getPackageForIntentSender", new GetPackageForIntentSender());
        hooks.put("getUidForIntentSender", new GetUidForIntentSender());

        // Broadcasts / receivers
        hooks.put("broadcastIntent", new BroadcastIntent("broadcastIntent"));
        hooks.put("broadcastIntentWithFeature", new BroadcastIntent("broadcastIntentWithFeature"));
        hooks.put("registerReceiver", new RegisterReceiver());
        hooks.put("registerReceiverWithFeature", new RegisterReceiverWithFeature());
        hooks.put("unregisterReceiver", new ForwardHook("unregisterReceiver"));

        // Uri permissions
        hooks.put("grantUriPermission", new GrantUriPermission());
        hooks.put("grantUriPermissionFromOwner", new ReplaceFirstPkgHook(SERVICE, "grantUriPermissionFromOwner"));
        hooks.put("checkGrantUriPermission", new ReplaceFirstPkgHook(SERVICE, "checkGrantUriPermission"));
        hooks.put("getPersistedUriPermissions", new ReplaceFirstPkgHook(SERVICE, "getPersistedUriPermissions"));
        hooks.put("checkUriPermission", new ConstantHook(PackageManager.PERMISSION_GRANTED));

        // Permissions / package names
        // All-files access: only MANAGE_EXTERNAL_STORAGE is granted; everything else goes to real AMS.
        hooks.put("checkPermission", new AllFilesAccessPermissionHook("checkPermission"));
        hooks.put("checkPermissionForDevice",
                new AllFilesAccessPermissionHook("checkPermissionForDevice"));
        hooks.put("getAppStartMode", new ReplacePkgHook(SERVICE, "getAppStartMode", ReplacePkgHook.LAST));
        hooks.put("setAppLockedVerifying", new ReplaceFirstPkgHook(SERVICE, "setAppLockedVerifying"));
        hooks.put("reportJunkFromApp", new ReplaceFirstPkgHook(SERVICE, "reportJunkFromApp"));
        hooks.put("updateDeviceOwner", new ReplaceFirstPkgHook(SERVICE, "updateDeviceOwner"));
        hooks.put("handleIncomingUser", new ReplaceSequencePkgHook("handleIncomingUser", 2));
        if (BuildCompat.isR()) {
            hooks.put("isTopActivityInFreeform", new ReplaceFirstPkgHook(SERVICE, "isTopActivityInFreeform"));
        }

        // Misc trivial hooks
        hooks.put("setRequestedOrientation", new ForwardHook("setRequestedOrientation"));
        hooks.put("registerUidObserver", new NoOpHook());
        hooks.put("unregisterUidObserver", new NoOpHook());
        hooks.put("updateConfiguration", new ConstantHook(Boolean.FALSE));

        hooks.put("getHistoricalProcessExitReasons", new GetHistoricalProcessExitReasons());

        // CommonStub hooks shared with ActivityTaskManagerStub.
        // Names moved off IActivityManager on R+ still exist on older ROMs (minSdk 23), so they stay.
        hooks.put("startActivity", new CommonStub.StartActivity(SERVICE, 2));
        hooks.put("startActivities", new CommonStub.StartActivities(SERVICE, 2));
        hooks.put("activityDestroyed", new CommonStub.ActivityDestroyed(SERVICE));
        hooks.put("activityResumed", new CommonStub.ActivityResumed(SERVICE));
        hooks.put("finishActivity", new CommonStub.FinishActivity(SERVICE));
        hooks.put("getCallingPackage", new CommonStub.GetCallingPackage(SERVICE));
        hooks.put("getCallingActivity", new CommonStub.GetCallingActivity(SERVICE));
        hooks.put("getTasks", new CommonStub.GetTasks(SERVICE));
        hooks.put("setTaskDescription", new CommonStub.SetTaskDescription(SERVICE));
        hooks.put("getPackageForToken", new CommonStub.GetPackageForToken(SERVICE));
        hooks.put("startNextMatchingActivity", new CommonStub.StartNextMatchingActivity());

        hooks.put("shouldUpRecreateTask", new CommonStub.ShouldUpRecreateTask());
        hooks.put("getPackageProcessState", new CommonStub.GetPackageProcessState());
        hooks.put("isUserRunning", new CommonStub.IsUserRunning());
        hooks.put("getCurrentUser", new CommonStub.GetCurrentUser(SERVICE));
        hooks.put("getServices", new CommonStub.GetServices(SERVICE));

        hooks.put("getPackageAskScreenCompat", new ReplaceSequencePkgHook("getPackageAskScreenCompat", 1));
        hooks.put("setPackageAskScreenCompat", new ReplaceSequencePkgHook("setPackageAskScreenCompat", 1));

        return hooks;
    }

    // Only getMemoryInfo/getMyMemoryState have a single DIR_OUT arg; out args are absent from data,
    // and decoding without these directions fails (hook silently stops firing).
    private static Map<String, int[]> buildOutParams() {
        final Map<String, int[]> outParams = new HashMap<>();
        outParams.put("getMemoryInfo", new int[]{AidlParcelCodec.DIR_OUT});
        outParams.put("getMyMemoryState", new int[]{AidlParcelCodec.DIR_OUT});
        return outParams;
    }

    // Explicit component or setPackage() may name an open system package.
    private static boolean isOpenSystemService(Intent intent) {
        return intent != null
                && (ClientSystemEnv.isOpenPackage(intent.getComponent())
                || ClientSystemEnv.isOpenPackage(intent.getPackage()));
    }

    /** Base for AM hooks that always own the reply. */
    private abstract static class ActivityHook extends BinderMethodHook {
        protected final Object askReal(String methodName, Object[] args) {
            return NativeCalls.callQuietly(SERVICE, methodName, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /** Pure forward; registered only to explicitly claim the transaction. */
    private static final class ForwardHook extends ActivityHook {
        private final String methodName;

        ForwardHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            return askReal(methodName, args);
        }
    }

    /** Local no-op for void methods (e.g. registerUidObserver). */
    private static final class NoOpHook extends ActivityHook {
        @Override
        protected Object beforeHook(Object[] args) {
            return null;
        }
    }

    /** Void + out-param hook: fill args[0] in place, return Boolean.TRUE sentinel; null on failure stays unclaimed. */
    private abstract static class OutParamHook extends BinderMethodHook {
        private final String methodName;

        OutParamHook(String methodName) {
            this.methodName = methodName;
        }

        /** Fills the out arg(s) in args; false leaves the transaction unclaimed. */
        protected abstract boolean fillOut(Object[] args);

        protected final boolean askRealOut(Object[] args) {
            try {
                // Real Stub$Proxy writes the out arg into the same args slot, so pass args itself.
                NativeCalls.call(SERVICE, methodName, args);
                return true;
            } catch (Throwable t) {
                Log.w(TAG, "real " + methodName + " failed; the transaction stays unclaimed", t);
                return false;
            }
        }

        @Override
        protected final Object beforeHook(Object[] args) {
            if (args == null) {
                return null;
            }
            return fillOut(args) ? Boolean.TRUE : null;
        }
    }

    /** Replace the Nth String (1-based) with host pkg; if that slot isn't a String, replace the last String. */
    private static final class ReplaceSequencePkgHook extends ActivityHook {
        private final String methodName;
        private final int sequence;

        ReplaceSequencePkgHook(String methodName, int sequence) {
            this.methodName = methodName;
            this.sequence = sequence;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (MethodParameterUtils.replaceSequenceAppPkg(args, sequence) == null) {
                MethodParameterUtils.replaceLastAppPkg(args);
            }
            return askReal(methodName, args);
        }
    }

    /** Grant only MANAGE_EXTERNAL_STORAGE; other permissions go to the real service. */
    private static final class AllFilesAccessPermissionHook extends ActivityHook {
        private final String methodName;

        AllFilesAccessPermissionHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (AllFilesAccess.isSupported()
                    && AllFilesAccess.hasManageExternalStoragePermission(args)) {
                return PackageManager.PERMISSION_GRANTED;
            }
            return askReal(methodName, args);
        }
    }

    private static final class GetMemoryInfo extends OutParamHook {
        GetMemoryInfo() {
            super("getMemoryInfo");
        }

        @Override
        protected boolean fillOut(Object[] args) {
            return askRealOut(args);
        }
    }

    /** Relay real state, then rename processName to the guest process (same reason as GetRunningAppProcesses). */
    private static final class GetMyMemoryState extends OutParamHook {
        GetMyMemoryState() {
            super("getMyMemoryState");
        }

        @Override
        protected boolean fillOut(Object[] args) {
            if (!askRealOut(args)) {
                return false;
            }
            final String guestProcessName = BClient.getVProcessName();
            if (guestProcessName != null && args.length > 0
                    && args[0] instanceof ActivityManager.RunningAppProcessInfo) {
                ((ActivityManager.RunningAppProcessInfo) args[0]).processName = guestProcessName;
            }
            return true;
        }
    }

    // Guests (QQ/MSF SSO checks) must see every sibling process under guest names. The server
    // returns the full set; fallback asks real AMS and at least renames the current process.
    private static final class GetRunningAppProcesses extends ActivityHook {
        @SuppressWarnings("unchecked")
        @Override
        protected Object beforeHook(Object[] args) {
            final String guestPackage = BClient.getVPackageName();
            if (guestPackage != null && BClient.getClientConfig() != null) {
                RunningAppProcessInfo processInfo =
                        BActivityManager.get().getRunningAppProcesses(guestPackage);
                if (processInfo != null && processInfo.appProcessInfoList != null
                        && !processInfo.appProcessInfoList.isEmpty()) {
                    return new ArrayList<>(processInfo.appProcessInfoList);
                }
            }
            Object result = askReal("getRunningAppProcesses", args);
            if (!(result instanceof List) || BClient.getClientConfig() == null) {
                return result;
            }
            final List<ActivityManager.RunningAppProcessInfo> processes =
                    (List<ActivityManager.RunningAppProcessInfo>) result;
            boolean findSelf = false;
            for (ActivityManager.RunningAppProcessInfo runningAppProcessInfo : processes) {
                if (runningAppProcessInfo.pid == Process.myPid()) {
                    runningAppProcessInfo.processName = BClient.getVProcessName();
                    findSelf = true;
                }
            }
            if (!findSelf) {
                processes.add(new ActivityManager.RunningAppProcessInfo(
                        BClient.getVProcessName(), Process.myPid(),
                        new String[]{BClient.getVPackageName()}));
            }
            return processes;
        }
    }

    /** Guest-owned providers are served via stub authority with userId 0; foreign providers get a caller-identity wrapper. */
    private static final class GetContentProvider extends ActivityHook {
        private static final String METHOD = "getContentProvider";

        private static void wrapForeignProvider(Object holder) {
            if (holder == null) {
                return;
            }
            try {
                Object provider = Reflector.with(holder).field("provider").get();
                if (!(provider instanceof IInterface)) {
                    return;
                }
                IInterface wrapped = ContentProviderStub.wrap(
                        (IInterface) provider, ClientCore.getInstance().getHostPackageName());
                if (wrapped != null) {
                    Reflector.with(holder).field("provider").set(wrapped);
                }
            } catch (Throwable t) {
                Log.w(TAG, "unable to wrap the content provider binder", t);
            }
        }

        private static int authIndex() {
            // Q adds callingPackage after authority.
            return BuildCompat.isQ() ? 2 : 1;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            final int authIndex = authIndex();
            if (args == null || authIndex >= args.length || !(args[authIndex] instanceof String)) {
                return askReal(METHOD, args);
            }
            final String auth = (String) args[authIndex];
            if (StubManifest.isStub(auth)) {
                return askReal(METHOD, args);
            }
            if (BuildCompat.isQ()) {
                // Q: args[1] is callingPackage.
                args[1] = ClientCore.getInstance().getHostPackageName();
            }
            if (auth.equals("settings") || auth.equals("media") || auth.equals("telephony")) {
                Object content = askReal(METHOD, args);
                ContentProviderDelegate.update(content, auth);
                return content;
            }
            Log.d(TAG, "hook getContentProvider: " + auth);

            final ProviderInfo providerInfo = BPackageManager.get()
                    .resolveContentProvider(auth, GET_META_DATA, BClient.getUserId());
            if (providerInfo == null
                    || !providerInfo.packageName.equals(BClient.getVPackageName())) {
                Object content = askReal(METHOD, args);
                wrapForeignProvider(content);
                return content;
            }

            // Guest-owned provider: stub authority, userId 0 (real AMS knows no guest user).
            IBinder providerBinder = null;
            if (BClient.getVpid() != -1) {
                ClientConfig clientConfig = BActivityManager.get()
                        .initProcess(providerInfo.packageName, providerInfo.processName,
                                BClient.getUserId());
                if (clientConfig.vpid != BClient.getVpid()) {
                    providerBinder = BActivityManager.get()
                            .acquireContentProviderClient(providerInfo);
                }
                args[authIndex] = StubManifest.getStubAuthorities(clientConfig.vpid);
                final int userIndex = authIndex + 1;
                if (userIndex < args.length) {
                    args[userIndex] = 0;
                }
            }
            Object content = askReal(METHOD, args);
            if (content == null) {
                return null;
            }
            try {
                Reflector.with(content).field("info").set(providerInfo);
            } catch (Throwable ignored) {
                // Some ROMs use a different holder field name; only affects displayed provider info.
            }
            if (providerBinder != null) {
                try {
                    Reflector.with(content)
                            .field("provider")
                            .set(ContentProviderNative.asInterface.call(providerBinder));
                } catch (Throwable t) {
                    Log.w(TAG, "unable to install the virtual provider binder", t);
                }
            }
            return content;
        }
    }

    /** Guest services start on the server; foreign ones go to real AMS. */
    private static final class StartService extends ActivityHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length < 3 || !(args[1] instanceof Intent)) {
                return askReal("startService", args);
            }
            final Intent intent = (Intent) args[1];
            final String resolvedType = args[2] instanceof String ? (String) args[2] : null;
            ResolveInfo resolveInfo = BPackageManager.get()
                    .resolveService(intent, 0, resolvedType, BClient.getUserId());
            if (resolveInfo == null) {
                return askReal("startService", args);
            }
            return BActivityManager.get().startService(intent, resolvedType, false,
                    BClient.getUserId());
        }
    }

    private static final class StopService extends ActivityHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length < 3 || !(args[1] instanceof Intent)) {
                return askReal("stopService", args);
            }
            final Intent intent = (Intent) args[1];
            final String resolvedType = args[2] instanceof String ? (String) args[2] : null;
            return BActivityManager.get().stopService(intent, resolvedType, BClient.getUserId());
        }
    }

    /**
     * GMS unsupported. Open system packages (WebView/Camera/android) go straight to real AMS with
     * host calling pkg: :black may be frozen (DeadObjectException) and WebView renderers need
     * their instanceName. Guest services: rewrite connection/instanceName, ask server, forward proxy intent.
     */
    private static final class BindService extends ActivityHook {
        private final String methodName;
        // Only clear instanceName for guest services; system-package sandboxes (WebView) need it.
        private final boolean clearInstanceName;

        BindService(String methodName, boolean clearInstanceName) {
            this.methodName = methodName;
            this.clearInstanceName = clearInstanceName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length < 5 || !(args[2] instanceof Intent)) {
                return askReal(methodName, args);
            }
            final Intent intent = (Intent) args[2];
            final String resolvedType = args[3] instanceof String ? (String) args[3] : null;
            final IServiceConnection connection =
                    args[4] instanceof IServiceConnection ? (IServiceConnection) args[4] : null;

            if (ComponentUtils.isGmsService(intent)) {
                return 0;
            }

            if (isOpenSystemService(intent)) {
                replaceCallingPackage(args);
                return askReal(methodName, args);
            }

            if (clearInstanceName && args.length > 6) {
                args[6] = null;
            }

            ResolveInfo resolveInfo = BPackageManager.get()
                    .resolveService(intent, 0, resolvedType, BClient.getUserId());
            if (resolveInfo != null) {
                Intent proxyIntent = BActivityManager.get().bindService(intent,
                        connection == null ? null : connection.asBinder(),
                        resolvedType,
                        BClient.getUserId());
                if (connection != null) {
                    args[4] = ServiceConnectionStubX.createProxy(connection, intent);
                }
                if (proxyIntent != null) {
                    args[2] = proxyIntent;
                    return askReal(methodName, args);
                }
            }
            return 0;
        }

        // bindService: callingPackage is args[6] on Q+; bindIsolated/bindServiceInstance: args[7].
        private void replaceCallingPackage(Object[] args) {
            if ("bindService".equals(methodName)) {
                if (BuildCompat.isQ() && args.length > 6 && args[6] instanceof String) {
                    args[6] = ClientCore.getInstance().getHostPackageName();
                }
                return;
            }
            if (args.length > 7 && args[7] instanceof String) {
                args[7] = ClientCore.getInstance().getHostPackageName();
            }
        }
    }

    /** Unregister on server, restore the original connection binder, then ask real. */
    private static final class UnbindService extends ActivityHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length < 1 || !(args[0] instanceof IServiceConnection)) {
                return askReal("unbindService", args);
            }
            IServiceConnection iServiceConnection = (IServiceConnection) args[0];
            BActivityManager.get()
                    .unbindService(iServiceConnection.asBinder(), BClient.getUserId());
            IServiceConnection delegate =
                    ServiceConnectionStubX.getDelegate(iServiceConnection.asBinder());
            if (delegate != null) {
                args[0] = delegate;
            }
            return askReal("unbindService", args);
        }
    }

    /** Service binder comes from the server; null is a valid result. */
    private static final class PeekService extends ActivityHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length < 2 || !(args[0] instanceof Intent)) {
                return askReal("peekService", args);
            }
            final Intent intent = (Intent) args[0];
            final String resolvedType = args[1] instanceof String ? (String) args[1] : null;
            return BActivityManager.get()
                    .peekService(intent, resolvedType, BClient.getUserId());
        }
    }

    /**
     * Rewrite caller pkg, default missing PendingIntent flags to FLAG_IMMUTABLE, point intents at
     * host StubActivity with sanitized URIs, then record the sender for the *ForIntentSender hooks.
     */
    private static final class GetIntentSender extends ActivityHook {
        private final String methodName;

        GetIntentSender(String methodName) {
            this.methodName = methodName;
        }

        private static int intentsIndex(Object[] args) {
            for (int i = 0; i < args.length; i++) {
                if (args[i] instanceof Intent[]) {
                    return i;
                }
            }
            // R+ prepends featureId.
            return BuildCompat.isR() ? 6 : 5;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null) {
                return askReal(methodName, args);
            }
            MethodParameterUtils.replaceFirstAppPkg(args);
            final int intentsIndex = intentsIndex(args);
            if (intentsIndex < 0 || intentsIndex >= args.length
                    || !(args[intentsIndex] instanceof Intent[])) {
                return askReal(methodName, args);
            }
            final Intent[] intents = (Intent[]) args[intentsIndex];

            // flags is two slots after intents.
            final int flagsIndex = intentsIndex + 2;
            if (args.length > flagsIndex && args[flagsIndex] instanceof Integer) {
                int flags = (int) args[flagsIndex];
                // FLAG_IMMUTABLE (0x04000000) / FLAG_MUTABLE (0x02000000): default to IMMUTABLE.
                if ((flags & 0x06000000) == 0) {
                    flags |= 0x04000000;
                    args[flagsIndex] = flags;
                }
            }

            for (int i = 0; i < intents.length; i++) {
                Intent intent = intents[i];
                if (intent == null) {
                    continue;
                }
                // ATMS holds the PendingIntent long-term; sanitize URIs now or send() fails URI checks.
                intents[i] = FileProviderHandler.sanitizeIntent(intent);
                intents[i].setComponent(new ComponentName(
                        ClientCore.getInstance().getHostPackageName(),
                        StubActivity.P0.class.getName()));
            }

            Object result = askReal(methodName, args);
            if (result instanceof IInterface) {
                try {
                    BActivityManager.get().recordIntentSender(((IInterface) result).asBinder(),
                            BClient.getVPackageName(), BClient.getVuid());
                } catch (Throwable ignored) {
                    // best effort
                }
            }
            return result;
        }
    }

    /** Recorded guest sender wins; unknown falls back to real AMS. */
    private static final class GetPackageForIntentSender extends ActivityHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof IInterface) {
                String pkg = BActivityManager.get()
                        .getPackageForIntentSender(((IInterface) args[0]).asBinder());
                if (pkg != null) {
                    return pkg;
                }
            }
            return askReal("getPackageForIntentSender", args);
        }
    }

    private static final class GetUidForIntentSender extends ActivityHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof IInterface) {
                int uid = BActivityManager.get()
                        .getUidForIntentSender(((IInterface) args[0]).asBinder());
                if (uid != -1) {
                    return uid;
                }
            }
            return askReal("getUidForIntentSender", args);
        }
    }

    /** Empty locally: real query needs DUMP for a guest package and would leak host exit history. */
    private static final class GetHistoricalProcessExitReasons extends ActivityHook {
        @Override
        protected Object beforeHook(Object[] args) {
            return new ArrayList<Object>();
        }
    }

    /**
     * Server builds the shadow intent; sanitize URI, null out String[] permission filters (host lacks
     * guest permissions) and clamp userId to the host user.
     */
    private static final class BroadcastIntent extends ActivityHook {
        private final String methodName;

        BroadcastIntent(String methodName) {
            this.methodName = methodName;
        }

        private static int intentIndex(Object[] args) {
            for (int i = 0; i < args.length; i++) {
                if (args[i] instanceof Intent) {
                    return i;
                }
            }
            return 1;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null) {
                return askReal(methodName, args);
            }
            final int intentIndex = intentIndex(args);
            if (intentIndex < 0 || intentIndex >= args.length
                    || !(args[intentIndex] instanceof Intent)) {
                return askReal(methodName, args);
            }
            final Intent intent = (Intent) args[intentIndex];
            final String resolvedType = args.length > intentIndex + 1
                    && args[intentIndex + 1] instanceof String
                    ? (String) args[intentIndex + 1] : null;
            Intent proxyIntent = BActivityManager.get()
                    .sendBroadcast(intent, resolvedType, BClient.getUserId());
            if (proxyIntent != null) {
                args[intentIndex] = FileProviderHandler.sanitizeIntent(proxyIntent);
            }
            for (int i = 0; i < args.length; i++) {
                if (args[i] instanceof String[]) {
                    args[i] = null;
                }
            }
            MethodParameterUtils.replaceBroadcastUserId(args);
            return askReal(methodName, args);
        }
    }

    // RECEIVER_* flags, Android 13+.
    private static final int RECEIVER_VISIBLE_TO_INSTANT_APPS = 0x1;
    private static final int RECEIVER_EXPORTED = 0x2;
    private static final int RECEIVER_NOT_EXPORTED = 0x4;

    // AMS rejects mixed export flags: NOT_EXPORTED wins; INSTANT_APPS alone implies EXPORTED;
    // with neither set default to NOT_EXPORTED (host targetSdk >= 33).
    private static int normalizeReceiverFlags(int flags) {
        if ((flags & RECEIVER_NOT_EXPORTED) != 0) {
            return flags & ~(RECEIVER_EXPORTED | RECEIVER_VISIBLE_TO_INSTANT_APPS);
        }
        if ((flags & RECEIVER_EXPORTED) != 0) {
            return flags;
        }
        if ((flags & RECEIVER_VISIBLE_TO_INSTANT_APPS) != 0) {
            return flags | RECEIVER_EXPORTED;
        }
        return flags | RECEIVER_NOT_EXPORTED;
    }

    private static void normalizeReceiverFlags(Object[] args, int flagsIndex) {
        if (args == null || flagsIndex < 0 || flagsIndex >= args.length
                || !(args[flagsIndex] instanceof Integer)) {
            return;
        }
        args[flagsIndex] = normalizeReceiverFlags((Integer) args[flagsIndex]);
    }

    /** Rewrite caller pkg, clear requiredPermission (args[4]), normalize flags (args[6]). */
    private static final class RegisterReceiver extends ActivityHook {
        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceFirstAppPkg(args);
            if (args != null && args.length > 4) {
                args[4] = null;
            }
            normalizeReceiverFlags(args, 6);
            return askReal("registerReceiver", args);
        }
    }

    /** Rewrite caller pkg and normalize flags (args[8]); last arg is flags, not userId. */
    private static final class RegisterReceiverWithFeature extends ActivityHook {
        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceFirstAppPkg(args);
            normalizeReceiverFlags(args, 8);
            return askReal("registerReceiverWithFeature", args);
        }
    }

    /** Clamp userId and swap the guest URI for a host FileProvider URI so the grant reaches the real provider. */
    private static final class GrantUriPermission extends ActivityHook {
        private static void replaceGuestUri(Object[] args) {
            if (args == null) {
                return;
            }
            for (int i = 0; i < args.length; i++) {
                if (args[i] instanceof Uri) {
                    Uri converted = FileProviderHandler.convertGuestUri(
                            BClient.getApplication(), (Uri) args[i]);
                    if (converted != null) {
                        args[i] = converted;
                    }
                    return;
                }
            }
        }

        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceLastUserId(args);
            replaceGuestUri(args);
            return askReal("grantUriPermission", args);
        }
    }
}
