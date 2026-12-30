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
package xin.micro.blackbox.client;

import android.app.Activity;
import android.app.Application;
import android.app.Service;
import android.app.job.JobInfo;
import android.app.job.JobService;
import android.content.ComponentName;
import android.content.ContentProviderClient;
import android.content.Intent;
import android.content.pm.ProviderInfo;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.IInterface;
import android.os.Looper;
import android.os.RemoteException;
import android.text.TextUtils;
import android.util.Log;

import java.util.Collections;
import java.util.List;
import java.util.Map;

import mirror.android.app.ActivityThread;
import mirror.android.app.ActivityThreadNMR1;
import mirror.android.app.ActivityThreadQ;
import mirror.com.android.internal.content.ReferrerIntent;
import xin.micro.blackbox.BEnvironmentX;
import xin.micro.blackbox.PathRedirect;
import xin.micro.blackbox.client.app.GuestApplication;
import xin.micro.blackbox.client.app.GuestReceivers;
import xin.micro.blackbox.client.app.ServiceFactory;
import xin.micro.blackbox.client.hook.proxies.context.providers.ContentProviderStub;
import xin.micro.blackbox.client.managers.BJobManager;
import xin.micro.blackbox.client.stub.ClientServiceManager;
import xin.micro.blackbox.entity.ClientConfig;
import xin.micro.blackbox.entity.am.ReceiverData;
import xin.micro.blackbox.share.plugins.PluginEvent;
import xin.micro.blackbox.share.plugins.PluginManager;
import xin.micro.blackbox.utils.compat.ActivityManagerCompat;

public class BClient extends IBClient.Stub {
    public static final String TAG = "BClient";

    private static final BClient INSTANCE = new BClient();
    private static volatile Object cachedMainThread;

    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private final GuestApplication guestApplication = new GuestApplication();
    private volatile ClientConfig clientConfig;

    public static BClient getClient() {
        return INSTANCE;
    }

    public static ClientConfig getClientConfig() {
        return getClient().clientConfig;
    }

    public static List<ProviderInfo> getProviders() {
        return getClient().guestApplication.getProviders();
    }

    public static String getVProcessName() {
        BClient client = getClient();
        if (client.clientConfig != null) {
            return client.clientConfig.processName;
        }
        return client.guestApplication.getProcessName();
    }

    public static String getVPackageName() {
        BClient client = getClient();
        if (client.clientConfig != null) {
            return client.clientConfig.packageName;
        }
        Application application = client.guestApplication.getApplication();
        return application == null ? null : application.getPackageName();
    }

    public static Application getApplication() {
        return getClient().guestApplication.getApplication();
    }

    public static int getVpid() {
        ClientConfig config = getClient().clientConfig;
        return config == null ? -1 : config.vpid;
    }

    public static int getVuid() {
        ClientConfig config = getClient().clientConfig;
        return config == null ? 10000 : config.vuid;
    }

    public static int getUserId() {
        ClientConfig config = getClient().clientConfig;
        return config == null ? 0 : config.userId;
    }

    public static Object mainThread() {
        Object thread = cachedMainThread;
        if (thread == null) {
            thread = ActivityThread.currentActivityThread.call();
            if (thread != null) {
                cachedMainThread = thread;
            }
        }
        return thread;
    }

    public void initProcess(ClientConfig config) {
        if (clientConfig != null) {
            throw new RuntimeException("reject init process: " + config.processName
                    + ", this process is : " + clientConfig.processName);
        }
        clientConfig = config;

        Log.e(TAG, "EVENT: Client Init Process");
        VMCore.native_setVpid(config.vpid);
        VMCore.native_initIoRedirect();

        PathRedirect.setVpid(config.vpid);
        String hostPackageName = ClientCore.getInstance().getHostPackageName();
        PathRedirect.configure(config.userId,
                BEnvironmentX.getVirtualRoot().getAbsolutePath(),
                BEnvironmentX.getExternalVirtualRoot().getAbsolutePath(),
                hostPackageName);

        BEnvironmentX.createSystemDirs(hostPackageName, config.userId);
        BEnvironmentX.createSystemDirs(config.packageName, config.userId);
        PluginManager.dispatchEvent(PluginEvent.ON_CLIENT_INIT, config);
    }

    public boolean isInit() {
        return guestApplication.isInit();
    }

    public Service createService(ServiceInfo serviceInfo) {
        bindIfNeeded(serviceInfo);
        return ServiceFactory.createService(serviceInfo, guestApplication.getClassLoader(),
                guestApplication.getApplication(), getActivityThread());
    }

    public JobService createJobService(ServiceInfo serviceInfo) {
        bindIfNeeded(serviceInfo);
        return ServiceFactory.createJobService(serviceInfo, guestApplication.getClassLoader(),
                guestApplication.getApplication(), getActivityThread());
    }

    private void bindIfNeeded(ServiceInfo serviceInfo) {
        if (!isInit()) {
            bindApplication(serviceInfo.packageName, serviceInfo.processName);
        }
    }

    @Override
    public void bindApplication() {
        if (!isInit()) {
            bindApplication(getVPackageName(), getVProcessName());
        }
    }

    public void bindApplication(final String packageName, final String processName) {
        guestApplication.bindApplication(packageName, processName);
    }

    @Override
    public IBinder getActivityThread() {
        return ActivityThread.getApplicationThread.call(mainThread());
    }

    @Override
    public void stopService(ComponentName componentName) {
        ClientServiceManager.get().stopService(componentName);
    }

    @Override
    public void restartJobService(String selfId) {
        if (TextUtils.isEmpty(selfId)) {
            return;
        }
        int separator = selfId.lastIndexOf('_');
        if (separator <= 0 || separator >= selfId.length() - 1) {
            Log.i(TAG, "restartJobService: malformed selfId, skip: " + selfId);
            return;
        }
        String processName = selfId.substring(0, separator);
        try {
            int jobId = Integer.parseInt(selfId.substring(separator + 1));
            JobInfo jobInfo = BJobManager.get().getPendingJob(processName, jobId);
            if (jobInfo != null) {
                BJobManager.get().schedule(jobInfo);
            }
        } catch (NumberFormatException e) {
            Log.i(TAG, "restartJobService: malformed selfId, ignore: " + selfId);
        }
    }

    @Override
    public IBinder acquireContentProviderClient(ProviderInfo providerInfo) throws RemoteException {
        if (!isInit()) {
            bindApplication();
        }
        ContentProviderClient client = ClientCore.getInstance().getContext()
                .getContentResolver().acquireContentProviderClient(providerInfo.authority);
        if (client == null) {
            return null;
        }
        IInterface iInterface = mirror.android.content.ContentProviderClient.mContentProvider
                .get(client);
        if (iInterface == null) {
            return null;
        }
        return ContentProviderStub.wrap(iInterface,
                ClientCore.getInstance().getHostPackageName()).asBinder();
    }

    @Override
    public IBinder peekService(Intent intent) {
        return ClientServiceManager.get().peekService(intent);
    }

    @Override
    public void finishActivity(final IBinder token) {
        mainHandler.post(new Runnable() {
            @Override
            public void run() {
                Map<IBinder, Object> activities = ActivityThread.mActivities.get(mainThread());
                if (activities == null) {
                    return;
                }
                Object clientRecord = activities.get(token);
                if (clientRecord == null) {
                    return;
                }
                Activity activity = ActivityThread.ActivityClientRecord.activity.get(clientRecord);
                if (activity == null) {
                    return;
                }
                while (activity.getParent() != null) {
                    activity = activity.getParent();
                }
                int resultCode = mirror.android.app.Activity.mResultCode.get(activity);
                Intent resultData = mirror.android.app.Activity.mResultData.get(activity);
                ActivityManagerCompat.finishActivity(token, resultCode, resultData);
                mirror.android.app.Activity.mFinished.set(activity, true);
            }
        });
    }

    @Override
    public boolean handleNewIntent(final IBinder token, final Intent intent) {
        if (token == null || !isActivityAlive(token)) {
            Log.w(TAG, "handleNewIntent: no live activity for token");
            return false;
        }
        mainHandler.post(new Runnable() {
            @Override
            public void run() {
                Intent newIntent;
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.LOLLIPOP_MR1) {
                    newIntent = ReferrerIntent.ctor.newInstance(intent,
                            ClientCore.getInstance().getHostPackageName());
                } else {
                    newIntent = intent;
                }
                if (ActivityThread.performNewIntents != null) {
                    ActivityThread.performNewIntents.call(mainThread(), token,
                            Collections.singletonList(newIntent));
                } else if (ActivityThreadNMR1.performNewIntents != null) {
                    ActivityThreadNMR1.performNewIntents.call(mainThread(), token,
                            Collections.singletonList(newIntent), true);
                } else if (ActivityThreadQ.handleNewIntent != null) {
                    ActivityThreadQ.handleNewIntent.call(mainThread(), token,
                            Collections.singletonList(newIntent));
                }
            }
        });
        return true;
    }

    private static boolean isActivityAlive(IBinder token) {
        try {
            Map<IBinder, Object> activities = ActivityThread.mActivities.get(mainThread());
            if (activities == null) {
                return true;
            }
            synchronized (activities) {
                return activities.containsKey(token);
            }
        } catch (Throwable e) {
            Log.w(TAG, "isActivityAlive: unable to inspect ActivityThread records", e);
            return true;
        }
    }

    @Override
    public void scheduleReceiver(ReceiverData data) throws RemoteException {
        if (!isInit()) {
            bindApplication();
        }
        mainHandler.post(new Runnable() {
            @Override
            public void run() {
                GuestReceivers.deliver(data, getApplication());
            }
        });
    }
}
