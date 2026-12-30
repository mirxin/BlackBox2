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
package xin.micro.blackbox.client.managers;

import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.pm.ProviderInfo;
import android.os.Bundle;
import android.os.DeadObjectException;
import android.os.IBinder;
import android.os.RemoteException;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.entity.ClientConfig;
import xin.micro.blackbox.entity.UnbindRecord;
import xin.micro.blackbox.entity.am.PendingResultData;
import xin.micro.blackbox.entity.am.RunningAppProcessInfo;
import xin.micro.blackbox.entity.am.RunningServiceInfo;
import xin.micro.blackbox.server.am.IBActivityManagerService;
import xin.micro.blackbox.share.ServicesNames;

public class BActivityManager extends BlackManager<IBActivityManagerService> {
    private static final BActivityManager activityManager = new BActivityManager();

    public static BActivityManager get() {
        return activityManager;
    }

    @Override
    protected String getServiceName() {
        return ServicesNames.ACTIVITY_MANAGER;
    }

    public ClientConfig initProcess(String packageName, String processName, int userId) {
        return call(s -> s.initProcess(packageName, processName, userId), null);
    }

    public void restartProcess(String packageName, String processName, int userId) {
        run(s -> s.restartProcess(packageName, processName, userId));
    }

    public void startActivity(Intent intent, int userId) {
        run(s -> s.startActivity(intent, userId));
    }

    public int startActivityAms(int userId, Intent intent, String resolvedType, IBinder resultTo, String resultWho,
                                int requestCode, int flags, Bundle options) {
        return call(s -> s.startActivityAms(userId, intent, resolvedType, resultTo, resultWho, requestCode, flags,
                options), -1);
    }

    public int startActivities(int userId, Intent[] intent, String[] resolvedType, IBinder resultTo, Bundle options) {
        return call(s -> s.startActivities(userId, intent, resolvedType, resultTo, options), -1);
    }

    public void scheduleBroadcastReceiver(
            Intent intent, PendingResultData pendingResultData, int userId) throws RemoteException {
        IBActivityManagerService service = getService();
        if (service == null) {
            throw new RemoteException("activity manager unavailable");
        }
        service.scheduleBroadcastReceiver(intent, pendingResultData, userId);
    }

    public void finishBroadcast(PendingResultData data) {
        run(s -> s.finishBroadcast(data));
    }

    public ComponentName startService(Intent intent, String resolvedType, boolean requireForeground, int userId) {
        return call(s -> s.startService(intent, resolvedType, requireForeground, userId), null);
    }

    public int stopService(Intent intent, String resolvedType, int userId) {
        return call(s -> s.stopService(intent, resolvedType, userId), -1);
    }

    public Intent bindService(Intent service, IBinder binder, String resolvedType, int userId) {
        return callRetry(s -> s.bindService(service, binder, resolvedType, userId), null);
    }

    public void unbindService(IBinder binder, int userId) {
        runRetry(s -> s.unbindService(binder, userId));
    }

    public void onStartCommand(Intent proxyIntent, int userId) {
        run(s -> s.onStartCommand(proxyIntent, userId));
    }

    public UnbindRecord onServiceUnbind(Intent proxyIntent, int userId) {
        return call(s -> s.onServiceUnbind(proxyIntent, userId), null);
    }

    public void onServiceDestroy(Intent proxyIntent, int userId) {
        run(s -> s.onServiceDestroy(proxyIntent, userId));
    }

    public IBinder acquireContentProviderClient(ProviderInfo providerInfo) {
        return call(s -> s.acquireContentProviderClient(providerInfo), null);
    }

    public Intent sendBroadcast(Intent intent, String resolvedType, int userId) {
        return call(s -> s.sendBroadcast(intent, resolvedType, userId), null);
    }

    public IBinder peekService(Intent intent, String resolvedType, int userId) {
        return call(s -> s.peekService(intent, resolvedType, userId), null);
    }

    public void onActivityCreated(int taskId, IBinder token, String activityRecordId) {
        run(s -> s.onActivityCreated(BClient.getUserId(), taskId, token, activityRecordId));
    }

    public void onActivityResumed(IBinder token) {
        run(s -> s.onActivityResumed(BClient.getUserId(), token));
    }

    public void onActivityDestroyed(IBinder token) {
        run(s -> s.onActivityDestroyed(BClient.getUserId(), token));
    }

    public void onFinishActivity(IBinder token) {
        run(s -> s.onFinishActivity(BClient.getUserId(), token));
    }

    public RunningServiceInfo getRunningServices(String callerPackage) {
        return call(s -> s.getRunningServices(callerPackage, BClient.getUserId()), null);
    }

    public RunningAppProcessInfo getRunningAppProcesses(String callerPackage) {
        return call(s -> s.getRunningAppProcesses(callerPackage, BClient.getUserId()), null);
    }

    public IBinder createActivityRecord(Intent intent, ActivityInfo info) {
        return call(s -> s.createActivityRecord(intent, info, BClient.getUserId()), null);
    }

    public String getPackageForToken(IBinder token) {
        return call(s -> s.getPackageForToken(token, BClient.getUserId()), null);
    }

    public ComponentName getTaskTopActivity(int taskId) {
        return call(s -> s.getTaskTopActivity(taskId, BClient.getUserId()), null);
    }

    public ComponentName getTaskBaseActivity(int taskId) {
        return call(s -> s.getTaskBaseActivity(taskId, BClient.getUserId()), null);
    }

    public String getCallingPackage(IBinder token) {
        return call(s -> s.getCallingPackage(token, BClient.getUserId()), null);
    }

    public ComponentName getCallingActivity(IBinder token) {
        return call(s -> s.getCallingActivity(token, BClient.getUserId()), null);
    }

    public void recordIntentSender(IBinder target, String packageName, int uid) {
        run(s -> s.getIntentSender(target, packageName, uid, BClient.getUserId()));
    }

    public String getPackageForIntentSender(IBinder target) {
        return call(s -> s.getPackageForIntentSender(target, BClient.getUserId()), null);
    }

    public int getUidForIntentSender(IBinder target) {
        return call(s -> s.getUidForIntentSender(target, BClient.getUserId()), -1);
    }

    @Override
    protected void onRemoteException(Exception e) {
        // A frozen/restarted server can still report isBinderAlive(); drop it so the next call re-resolves.
        if (e instanceof DeadObjectException) {
            resetService();
            ServicesMain.getInstance().invalidate(ServicesNames.ACTIVITY_MANAGER);
        }
    }
}
