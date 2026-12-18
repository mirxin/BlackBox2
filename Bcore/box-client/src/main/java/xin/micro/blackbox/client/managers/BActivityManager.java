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

/**
 * Created by Milk on 4/14/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶 つ０
 * しーＪ
 * 此处无Bug
 */
public class BActivityManager {
    private static final BActivityManager activityManager = new BActivityManager();
    private IBActivityManagerService service;

    public static BActivityManager get() {
        return activityManager;
    }

    public ClientConfig initProcess(String packageName, String processName, int userId) {
        try {
            return getService().initProcess(packageName, processName, userId);
        } catch (RemoteException e) {
            onRemoteException(e);
        }
        return null;
    }

    public void restartProcess(String packageName, String processName, int userId) {
        try {
            getService().restartProcess(packageName, processName, userId);
        } catch (RemoteException e) {
            onRemoteException(e);
        }
    }

    public void startActivity(Intent intent, int userId) {
        try {
            getService().startActivity(intent, userId);
        } catch (RemoteException e) {
            onRemoteException(e);
        }
    }

    public int startActivityAms(int userId, Intent intent, String resolvedType, IBinder resultTo, String resultWho,
                                int requestCode, int flags, Bundle options) {
        try {
            return getService().startActivityAms(userId, intent, resolvedType, resultTo, resultWho, requestCode, flags,
                    options);
        } catch (RemoteException e) {
            onRemoteException(e);
        }
        return -1;
    }

    public int startActivities(int userId, Intent[] intent, String[] resolvedType, IBinder resultTo, Bundle options) {
        try {
            return getService().startActivities(userId, intent, resolvedType, resultTo, options);
        } catch (RemoteException e) {
            onRemoteException(e);
        }
        return -1;
    }

    public void scheduleBroadcastReceiver(
            Intent intent, PendingResultData pendingResultData, int userId) throws RemoteException {
        getService().scheduleBroadcastReceiver(intent, pendingResultData, userId);
    }

    public void finishBroadcast(PendingResultData data) {
        try {
            getService().finishBroadcast(data);
        } catch (RemoteException e) {
            onRemoteException(e);
        }
    }

    public ComponentName startService(Intent intent, String resolvedType, boolean requireForeground, int userId) {
        try {
            return getService().startService(intent, resolvedType, requireForeground, userId);
        } catch (RemoteException e) {
            onRemoteException(e);
        }
        return null;
    }

    public int stopService(Intent intent, String resolvedType, int userId) {
        try {
            return getService().stopService(intent, resolvedType, userId);
        } catch (RemoteException e) {
            onRemoteException(e);
        }
        return -1;
    }

    public Intent bindService(Intent service, IBinder binder, String resolvedType, int userId) {
        IBActivityManagerService am = getService();
        if (am == null) {
            return null;
        }
        try {
            return am.bindService(service, binder, resolvedType, userId);
        } catch (RemoteException e) {
            onRemoteException(e);
            // 服务端刚才可能被冻结/重启：重新解析 binder 后再试一次。
            // 冻结时内核是 fail-fast（BR_FROZEN_REPLY），不会阻塞，所以重试是安全的。
            am = getService();
            if (am != null) {
                try {
                    return am.bindService(service, binder, resolvedType, userId);
                } catch (RemoteException retry) {
                    onRemoteException(retry);
                }
            }
        }
        return null;
    }

    public void unbindService(IBinder binder, int userId) {
        IBActivityManagerService am = getService();
        if (am == null) {
            return;
        }
        try {
            am.unbindService(binder, userId);
        } catch (RemoteException e) {
            onRemoteException(e);
            am = getService();
            if (am != null) {
                try {
                    am.unbindService(binder, userId);
                } catch (RemoteException retry) {
                    onRemoteException(retry);
                }
            }
        }
    }

    public void onStartCommand(Intent proxyIntent, int userId) {
        try {
            getService().onStartCommand(proxyIntent, userId);
        } catch (RemoteException e) {
            onRemoteException(e);
        }
    }

    public UnbindRecord onServiceUnbind(Intent proxyIntent, int userId) {
        try {
            return getService().onServiceUnbind(proxyIntent, userId);
        } catch (RemoteException e) {
            onRemoteException(e);
        }
        return null;
    }

    public void onServiceDestroy(Intent proxyIntent, int userId) {
        try {
            getService().onServiceDestroy(proxyIntent, userId);
        } catch (RemoteException e) {
            onRemoteException(e);
        }
    }

    public IBinder acquireContentProviderClient(ProviderInfo providerInfo) {
        try {
            return getService().acquireContentProviderClient(providerInfo);
        } catch (RemoteException e) {
            onRemoteException(e);
        }
        return null;
    }

    public Intent sendBroadcast(Intent intent, String resolvedType, int userId) {
        try {
            return getService().sendBroadcast(intent, resolvedType, userId);
        } catch (RemoteException e) {
            onRemoteException(e);
        }
        return null;
    }

    public IBinder peekService(Intent intent, String resolvedType, int userId) {
        try {
            return getService().peekService(intent, resolvedType, userId);
        } catch (RemoteException e) {
            onRemoteException(e);
        }
        return null;
    }

    public void onActivityCreated(int taskId, IBinder token, String activityRecordId) {
        try {
            getService().onActivityCreated(BClient.getUserId(), taskId, token, activityRecordId);
        } catch (RemoteException e) {
            onRemoteException(e);
        }
    }

    public void onActivityResumed(IBinder token) {
        try {
            getService().onActivityResumed(BClient.getUserId(), token);
        } catch (RemoteException e) {
            onRemoteException(e);
        }
    }

    public void onActivityDestroyed(IBinder token) {
        try {
            getService().onActivityDestroyed(BClient.getUserId(), token);
        } catch (RemoteException e) {
            onRemoteException(e);
        }
    }

    public void onFinishActivity(IBinder token) {
        try {
            getService().onFinishActivity(BClient.getUserId(), token);
        } catch (RemoteException e) {
            onRemoteException(e);
        }
    }

    public RunningServiceInfo getRunningServices(String callerPackage) {
        try {
            return getService().getRunningServices(callerPackage, BClient.getUserId());
        } catch (RemoteException e) {
            onRemoteException(e);
        }
        return null;
    }

    /**
     * guest 自己的进程列表（每个进程的名字都已换成 guest 进程名）。
     *
     * <p>服务端 {@code BActivityManagerService#getRunningAppProcesses} 早就实现了正确逻辑，
     * 之前 client 侧一直没接。QQ/MSF 靠这张表找同应用的兄弟进程，见
     * {@code ActivityManagerStub.GetRunningAppProcesses}。</p>
     */
    public RunningAppProcessInfo getRunningAppProcesses(String callerPackage) {
        try {
            return getService().getRunningAppProcesses(callerPackage, BClient.getUserId());
        } catch (RemoteException e) {
            onRemoteException(e);
        }
        return null;
    }

    public IBinder createActivityRecord(Intent intent, ActivityInfo info) {
        try {
            return getService().createActivityRecord(intent, info, BClient.getUserId());
        } catch (RemoteException e) {
            onRemoteException(e);
        }
        return null;
    }

    public String getPackageForToken(IBinder token) {
        try {
            return getService().getPackageForToken(token, BClient.getUserId());
        } catch (RemoteException e) {
            onRemoteException(e);
        }
        return null;
    }

    public ComponentName getTaskTopActivity(int taskId) {
        try {
            return getService().getTaskTopActivity(taskId, BClient.getUserId());
        } catch (RemoteException e) {
            onRemoteException(e);
        }
        return null;
    }

    public ComponentName getTaskBaseActivity(int taskId) {
        try {
            return getService().getTaskBaseActivity(taskId, BClient.getUserId());
        } catch (RemoteException e) {
            onRemoteException(e);
        }
        return null;
    }

    public String getCallingPackage(IBinder token) {
        try {
            return getService().getCallingPackage(token, BClient.getUserId());
        } catch (RemoteException e) {
            onRemoteException(e);
        }
        return null;
    }

    public ComponentName getCallingActivity(IBinder token) {
        try {
            return getService().getCallingActivity(token, BClient.getUserId());
        } catch (RemoteException e) {
            onRemoteException(e);
        }
        return null;
    }

    public void recordIntentSender(IBinder target, String packageName, int uid) {
        try {
            getService().getIntentSender(target, packageName, uid, BClient.getUserId());
        } catch (RemoteException e) {
            onRemoteException(e);
        }
    }

    public String getPackageForIntentSender(IBinder target) {
        try {
            return getService().getPackageForIntentSender(target, BClient.getUserId());
        } catch (RemoteException e) {
            onRemoteException(e);
        }
        return null;
    }

    public int getUidForIntentSender(IBinder target) {
        try {
            return getService().getUidForIntentSender(target, BClient.getUserId());
        } catch (RemoteException e) {
            onRemoteException(e);
        }
        return -1;
    }

    /**
     * 服务端进程被 Cached Apps Freezer 冻结（"Transaction failed because process frozen"）
     * 或被杀重启时，缓存的 binder 可能仍然 {@code isBinderAlive() == true}。
     * 收到 {@code DeadObjectException} 后必须丢弃缓存，下一次 getService() 会重新
     * 通过 BindProvider 获取 binder，这一步会顺带让系统把 :black 拉回前台/重启。
     */
    private void onRemoteException(RemoteException e) {
        if (e instanceof DeadObjectException) {
            service = null;
            ServicesMain.getInstance().invalidate(ServicesNames.ACTIVITY_MANAGER);
        }
        e.printStackTrace();
    }

    private IBActivityManagerService getService() {
        if (service != null && service.asBinder().isBinderAlive()) {
            return service;
        }
        IBinder binder = ServicesMain.getInstance().getService(ServicesNames.ACTIVITY_MANAGER);
        if (binder == null) {
            return null;
        }
        service = IBActivityManagerService.Stub.asInterface(binder);
        return service;
    }
}
