// IBActivityManagerService.aidl
package xin.micro.blackbox.server.am;

import android.content.Intent;
import android.content.ComponentName;
import android.content.pm.ServiceInfo;
import android.content.pm.ActivityInfo;
import android.content.pm.ProviderInfo;
import android.os.IBinder;
import java.lang.String;
import android.app.IServiceConnection;
import xin.micro.blackbox.entity.ClientConfig;
import xin.micro.blackbox.entity.UnbindRecord;
import xin.micro.blackbox.entity.am.RunningAppProcessInfo;
import xin.micro.blackbox.entity.am.PendingResultData;
import xin.micro.blackbox.entity.am.RunningServiceInfo;
import android.os.Bundle;

// Declare any non-default types here with import statements

interface IBActivityManagerService {
    ClientConfig initProcess(String packageName, String processName, int userId);
    void restartProcess(String packageName, String processName, int userId);

    void startActivity(in Intent intent, int userId);
    int startActivityAms(int userId, in Intent intent, String resolvedType, IBinder resultTo, String resultWho, int requestCode, int flags, in Bundle options);
    int startActivities(int userId, in Intent[] intent, in String[] resolvedType, IBinder resultTo, in Bundle options);

    ComponentName startService(in Intent intent, String resolvedType, boolean requireForeground, int userId);
    int stopService(in Intent intent, in String resolvedType, int userId);

    Intent bindService(in Intent service, in IBinder binder, String resolvedType, int userId);
    void unbindService(in IBinder binder, int userId);

    void stopServiceToken(in ComponentName className, in IBinder token, int userId);

    void onStartCommand(in Intent proxyIntent, int userId);
    UnbindRecord onServiceUnbind(in Intent proxyIntent, int userId);
    void onServiceDestroy(in Intent proxyIntent, int userId);

    IBinder acquireContentProviderClient(in ProviderInfo providerInfo);
    Intent sendBroadcast(in Intent intent, String resolvedType, int userId);
    IBinder peekService(in Intent intent, String resolvedType, int userId);

    // userId is passed explicitly: the server must not depend on resolving the caller pid, a
    // single failed lookup used to drop every lifecycle report silently.
    void onActivityCreated(int userId, int taskId, IBinder token, String activityRecordId);
    void onActivityResumed(int userId, IBinder token);
    void onActivityDestroyed(int userId, IBinder token);
    void onFinishActivity(int userId, IBinder token);

    RunningAppProcessInfo getRunningAppProcesses(String callerPackage, int userId);
    RunningServiceInfo getRunningServices(String callerPackage, int userId);

    void scheduleBroadcastReceiver(in Intent intent, in PendingResultData pendingResultData, int userId);
    void finishBroadcast(in PendingResultData data);

    String getCallingPackage(in IBinder token, int userId);
    ComponentName getCallingActivity(in IBinder token, int userId);

    ComponentName getTaskTopActivity(int taskId, int userId);

    String getPackageForToken(in IBinder token, int userId);

    IBinder createActivityRecord(in Intent intent, in ActivityInfo info, int userId);
    ComponentName getTaskBaseActivity(int taskId, int userId);

    void getIntentSender(in IBinder target, String packageName, int uid, int userId);
    String getPackageForIntentSender(in IBinder target, int userId);
    int getUidForIntentSender(in IBinder target, int userId);
}