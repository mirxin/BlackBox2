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
package xin.micro.blackbox.client.app;

import android.app.Application;
import android.app.Instrumentation;
import android.content.ComponentName;
import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.ProviderInfo;
import android.os.Build;
import android.os.ConditionVariable;
import android.os.Handler;
import android.os.Looper;
import android.os.StrictMode;
import android.util.Log;
import android.webkit.WebView;

import java.security.Security;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

import mirror.android.app.ActivityThread;
import mirror.android.app.ContextImpl;
import mirror.android.app.LoadedApk;
import mirror.android.security.net.config.NetworkSecurityConfigProvider;
import mirror.dalvik.system.VMRuntime;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.debug.DebugInputBridge;
import xin.micro.blackbox.client.hook.HookManager;
import xin.micro.blackbox.client.hook.delegate.ActivityLifecycleDelegate;
import xin.micro.blackbox.client.hook.delegate.AppInstrumentation;
import xin.micro.blackbox.client.hook.env.GuestOatProbe;
import xin.micro.blackbox.client.hook.env.VirtualRuntime;
import xin.micro.blackbox.client.hook.fixer.ContextFixer;
import xin.micro.blackbox.client.hook.proxies.app.HCallbackStub;
import xin.micro.blackbox.client.managers.BLocationManager;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.client.utils.AppCompatCompat;
import xin.micro.blackbox.share.plugins.PluginEvent;
import xin.micro.blackbox.share.plugins.PluginManager;
import xin.micro.blackbox.utils.SystemLibraryCompat;
import xin.micro.blackbox.utils.compat.StrictModeCompat;

public final class GuestApplication {

    private static final String TAG = BClient.TAG;

    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private final ProviderInstaller providerInstaller = new ProviderInstaller();
    private final List<ProviderInfo> providers = new ArrayList<>();

    private volatile boolean bound;
    private volatile String boundProcessName;
    private volatile Application application;
    private volatile ClassLoader classLoader;
    private volatile Object loadedApk;

    public void bindApplication(final String packageName, final String processName) {
        PluginManager.dispatchEvent(PluginEvent.ON_CLIENT_BIND_APPLICATION, packageName, processName);
        if (Looper.myLooper() != Looper.getMainLooper()) {
            final ConditionVariable conditionVariable = new ConditionVariable();
            mainHandler.post(new Runnable() {
                @Override
                public void run() {
                    bindOnMainThread(packageName, processName);
                    conditionVariable.open();
                }
            });
            conditionVariable.block();
        } else {
            bindOnMainThread(packageName, processName);
        }
    }

    private synchronized void bindOnMainThread(String packageName, String processName) {
        Log.i("[CoreApp]", "EVENT: handleBindApplication");

        PackageInfo packageInfo = BPackageManager.get().getPackageInfo(packageName,
                PackageManager.GET_PROVIDERS, BClient.getUserId());
        if (packageInfo == null) {
            throw new RuntimeException("packageInfo is null");
        }
        ApplicationInfo applicationInfo = packageInfo.applicationInfo;
        if (packageInfo.providers == null) {
            packageInfo.providers = new ProviderInfo[]{};
        }
        providers.addAll(Arrays.asList(packageInfo.providers));

        Object activityThread = BClient.mainThread();
        Object threadBindData = ActivityThread.mBoundApplication.get(activityThread);
        Context packageContext = createPackageContext(applicationInfo);
        Object guestLoadedApk = ContextImpl.mPackageInfo.get(packageContext);
        this.loadedApk = guestLoadedApk;

        LoadedApk.mSecurityViolation.set(guestLoadedApk, false);
        LoadedApk.mApplicationInfo.set(guestLoadedApk, applicationInfo);
        GuestApk.applySplitApks(guestLoadedApk, applicationInfo);
        GuestApk.installResources(applicationInfo, packageContext);
        GuestApk.sanitizeNetworkSecurityConfigResource(applicationInfo, packageContext);
        GuestApk.logState(applicationInfo);

        ClassLoader guestClassLoader = null;
        boolean loaderResolved = false;
        try {
            guestClassLoader = (ClassLoader) LoadedApk.getClassLoader.call(guestLoadedApk);
            loaderResolved = true;
            this.classLoader = guestClassLoader;
        } catch (Throwable e) {
            Log.e(TAG, "unable to resolve guest class loader", e);
        }

        if (loaderResolved) {
            try {
                PluginManager.dispatchEvent(PluginEvent.BEFORE_APPLICATION_CREATE,
                        packageName, processName, guestClassLoader, applicationInfo);
            } catch (Throwable e) {
                Log.e(TAG, "plugin BEFORE_APPLICATION_CREATE failed", e);
            }
            try {
                SystemLibraryCompat.ensureApacheHttpLoaded(applicationInfo, guestClassLoader);
            } catch (Throwable e) {
                Log.e(TAG, "ensure system libraries failed", e);
            }
            try {
                GuestOatProbe.dump(applicationInfo, guestClassLoader);
            } catch (Throwable e) {
                Log.e(TAG, "oat probe failed", e);
            }
        }

        int targetSdkVersion = applicationInfo.targetSdkVersion;
        if (targetSdkVersion < Build.VERSION_CODES.GINGERBREAD) {
            StrictMode.ThreadPolicy newPolicy = new StrictMode.ThreadPolicy.Builder(
                    StrictMode.getThreadPolicy()).permitNetwork().build();
            StrictMode.setThreadPolicy(newPolicy);
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N
                && targetSdkVersion < Build.VERSION_CODES.N) {
            StrictModeCompat.disableDeathOnFileUriExposure();
        }
        try {
            VMRuntime.setTargetSdkVersion.call(VMRuntime.getRuntime.call(), targetSdkVersion);
        } catch (Exception e) {
            Log.d(TAG, "setTargetSdkVersion failed", e);
        }
        AppCompatCompat.applyForGuest(targetSdkVersion);

        try {
            ActivityThread.AppBindData.instrumentationName.set(threadBindData,
                    new ComponentName(applicationInfo.packageName, Instrumentation.class.getName()));
            ActivityThread.AppBindData.appInfo.set(threadBindData, applicationInfo);
            ActivityThread.AppBindData.info.set(threadBindData, guestLoadedApk);
            ActivityThread.AppBindData.processName.set(threadBindData, processName);
            ActivityThread.AppBindData.providers.set(threadBindData, new ArrayList<ProviderInfo>());
        } catch (Exception e) {
            Log.w(TAG, "unable to update ActivityThread AppBindData", e);
        }
        this.boundProcessName = processName;
        this.bound = true;

        if (NetworkSecurityConfigProvider.install != null) {
            Security.removeProvider("AndroidNSSP");
            NetworkSecurityConfigProvider.install.call(packageContext);
        }

        try {
            VirtualRuntime.setupRuntime(processName);
        } catch (Throwable e) {
            Log.e(TAG, "setupRuntime before makeApplication failed", e);
        }

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            try {
                WebView.setDataDirectorySuffix(
                        BClient.getUserId() + ":" + packageName + ":" + processName);
            } catch (Throwable e) {
                Log.w(TAG, "setDataDirectorySuffix failed", e);
            }
        }

        try {
            BLocationManager.get().applyToDeviceConfig(packageName, BClient.getUserId());
        } catch (Throwable e) {
            Log.w(TAG, "apply fake location config failed", e);
        }

        try {
            Application application = LoadedApk.makeApplication.call(guestLoadedApk, false, null);
            if (application == null) {
                throw new NullPointerException("application is null");
            }
            this.application = application;
            ActivityThread.mInitialApplication.set(activityThread, application);
            ContextFixer.fix((Context) ActivityThread.getSystemContext.call(activityThread));
            ContextFixer.fix(application);
            providerInstaller.installAll(application, processName, providers);
            AppInstrumentation.get().callApplicationOnCreate(application);
            providerInstaller.retryDeferred(application);
            PluginManager.dispatchEvent(PluginEvent.AFTER_APPLICATION_CREATE,
                    packageName, processName, application);
            GuestReceivers.register(application, guestClassLoader);
            DebugInputBridge.install(application);
            application.registerActivityLifecycleCallbacks(new ActivityLifecycleDelegate());
            HookManager.get().checkEnv(HCallbackStub.class);
        } catch (Exception e) {
            throw new RuntimeException("Unable to makeApplication", e);
        }
        VirtualRuntime.setupRuntime(processName);
    }

    private Context createPackageContext(ApplicationInfo info) {
        try {
            return ClientCore.getInstance().getContext().createPackageContext(info.packageName,
                    Context.CONTEXT_INCLUDE_CODE | Context.CONTEXT_IGNORE_SECURITY);
        } catch (Exception e) {
            throw new RuntimeException("Unable to create package context " + info.packageName, e);
        }
    }

    public boolean isInit() {
        return bound;
    }

    public Application getApplication() {
        return application;
    }

    public List<ProviderInfo> getProviders() {
        return providers;
    }

    public String getProcessName() {
        return boundProcessName;
    }

    public ClassLoader getClassLoader() {
        ClassLoader loader = classLoader;
        if (loader == null) {
            Object apk = loadedApk;
            if (apk != null) {
                loader = (ClassLoader) LoadedApk.getClassLoader.call(apk);
                classLoader = loader;
            }
        }
        return loader;
    }
}
