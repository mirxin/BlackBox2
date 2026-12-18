package xin.micro.blackbox.server.am;

import static android.content.pm.PackageManager.GET_META_DATA;

import android.app.ActivityManager;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ProviderInfo;
import android.content.pm.ResolveInfo;
import android.os.Binder;
import android.os.Bundle;
import android.os.IBinder;
import android.os.RemoteException;

import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

import xin.micro.blackbox.entity.ClientConfig;
import xin.micro.blackbox.entity.UnbindRecord;
import xin.micro.blackbox.entity.am.PendingResultData;
import xin.micro.blackbox.entity.am.ReceiverData;
import xin.micro.blackbox.entity.am.RunningAppProcessInfo;
import xin.micro.blackbox.entity.am.RunningServiceInfo;
import xin.micro.blackbox.server.BProcessManager;
import xin.micro.blackbox.server.ISystemService;
import xin.micro.blackbox.server.ProcessRecord;
import xin.micro.blackbox.server.pm.BPackageManagerService;
import xin.micro.blackbox.server.ServiceCore;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.Slog;

/**
 * Created by Milk on 3/31/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶 つ０
 * しーＪ
 * 此处无Bug
 */
public class BActivityManagerService extends IBActivityManagerService.Stub implements ISystemService {
    public static final String TAG = "BActivityManagerService";
    private static final BActivityManagerService service = new BActivityManagerService();
    private final Map<Integer, UserSpace> userSpaceMap = new ConcurrentHashMap<>();
    private final BPackageManagerService pms = BPackageManagerService.get();
    private final BroadcastManager broadcastManager;

    @FunctionalInterface
    private interface StackAction {
        void run(ActivityStack stack) throws RemoteException;
    }

    @FunctionalInterface
    private interface StackFunction<T> {
        T run(ActivityStack stack) throws RemoteException;
    }

    @FunctionalInterface
    private interface ServiceAction {
        void run(ActiveServices services) throws RemoteException;
    }

    @FunctionalInterface
    private interface ServiceFunction<T> {
        T run(ActiveServices services) throws RemoteException;
    }

    public static BActivityManagerService get() {
        return service;
    }

    private BActivityManagerService() {
        broadcastManager = BroadcastManager.startSystem(this, pms);
    }

    private ProcessRecord findProcessByCallingPid() {
        return BProcessManager.get().findProcessByPid(Binder.getCallingPid());
    }

    private UserSpace getOrCreateSpaceLocked(int userId) {
        return userSpaceMap.computeIfAbsent(userId, ignored -> new UserSpace());
    }

    private void runWithStackLocked(int userId, StackAction action) throws RemoteException {
        UserSpace userSpace = getOrCreateSpaceLocked(userId);
        synchronized (userSpace.stack) {
            action.run(userSpace.stack);
        }
    }

    private <T> T readWithStackLocked(int userId, StackFunction<T> action) throws RemoteException {
        UserSpace userSpace = getOrCreateSpaceLocked(userId);
        synchronized (userSpace.stack) {
            return action.run(userSpace.stack);
        }
    }

    private void runWithServiceLocked(int userId, ServiceAction action) throws RemoteException {
        UserSpace userSpace = getOrCreateSpaceLocked(userId);
        synchronized (userSpace.activeServices) {
            action.run(userSpace.activeServices);
        }
    }

    private <T> T readWithServiceLocked(int userId, ServiceFunction<T> action) throws RemoteException {
        UserSpace userSpace = getOrCreateSpaceLocked(userId);
        synchronized (userSpace.activeServices) {
            return action.run(userSpace.activeServices);
        }
    }

    @Override
    public ComponentName startService(Intent intent, String resolvedType, boolean requireForeground, int userId)
            throws RemoteException {
        runWithServiceLocked(userId, services -> services.startService(intent, resolvedType, requireForeground, userId));
        return null;
    }

    @Override
    public IBinder acquireContentProviderClient(ProviderInfo providerInfo) throws RemoteException {
        int callingPid = Binder.getCallingPid();
        ProcessRecord processRecord = BProcessManager.get().startProcessIfNeedLocked(providerInfo.packageName,
                providerInfo.processName,
                BProcessManager.get().getUserIdByCallingPid(callingPid),
                -1,
                Binder.getCallingUid(),
                Binder.getCallingPid());
        if (processRecord == null) {
            throw new RuntimeException("Unable to create process " + providerInfo.name);
        }
        try {
            return processRecord.client.acquireContentProviderClient(providerInfo);
        } catch (Throwable t) {
            Slog.e(TAG, "acquireContentProviderClient error", t);
            return null;
        }
    }

    @Override
    public Intent sendBroadcast(Intent intent, String resolvedType, int userId) throws RemoteException {
        List<ResolveInfo> resolves = pms.queryBroadcastReceivers(intent, GET_META_DATA, resolvedType, userId);

        for (ResolveInfo resolve : resolves) {
            ProcessRecord processRecord = BProcessManager.get().findProcessRecord(
                    resolve.activityInfo.packageName, 
                    resolve.activityInfo.processName, 
                    userId);
            if (processRecord == null) {
                continue;
            }
            try {
                processRecord.client.bindApplication();
            } catch (RemoteException e) {
                Slog.e(TAG, "bindApplication error", e);
            }
        }

        Intent shadow = new Intent(intent);
        shadow.setPackage(ProcessCore.getInstance().getHostPackageName());
        shadow.setComponent(null);
        shadow.setAction(intent.getAction());
        return shadow;
    }

    @Override
    public IBinder peekService(Intent intent, String resolvedType, int userId) throws RemoteException {
        return readWithServiceLocked(userId, services -> services.peekService(intent, resolvedType, userId));
    }

    @Override
    public void onActivityCreated(int userId, int taskId, IBinder token, String activityRecordId) throws RemoteException {
        if (activityRecordId == null) {
            Slog.w(TAG, "onActivityCreated: null activity record id");
            return;
        }
        runWithStackLocked(userId, stack -> {
            ActivityRecord record = stack.findLaunchingActivity(activityRecordId);
            if (record == null) {
                Slog.w(TAG, "onActivityCreated: unknown record " + activityRecordId);
                return;
            }
            // The caller pid lookup is only best effort: it used to be mandatory, so one failed
            // lookup dropped the report and left the stack pointing at a record that no longer
            // existed on the client side.
            ProcessRecord process = findProcessByCallingPid();
            if (process == null) {
                process = BProcessManager.get().findProcessRecord(
                        record.info.packageName, record.info.processName, userId);
            }
            if (process == null) {
                Slog.w(TAG, "onActivityCreated: no process record for " + record.info.name);
            }
            stack.onActivityCreated(process, taskId, token, record);
        });
    }

    @Override
    public void onActivityResumed(int userId, IBinder token) throws RemoteException {
        runWithStackLocked(userId, stack -> stack.onActivityResumed(userId, token));
    }

    @Override
    public void onActivityDestroyed(int userId, IBinder token) throws RemoteException {
        runWithStackLocked(userId, stack -> stack.onActivityDestroyed(userId, token));
    }

    @Override
    public void onFinishActivity(int userId, IBinder token) throws RemoteException {
        runWithStackLocked(userId, stack -> stack.onFinishActivity(userId, token));
    }

    /**
     * A guest process died. Its activities went down with it, without the framework sending any
     * destroy callback, so the stack has to forget them here.
     */
    public void onProcessDied(ProcessRecord record) {
        if (record == null) {
            return;
        }
        UserSpace userSpace = userSpaceMap.get(record.userId);
        if (userSpace == null) {
            // Nothing was ever launched for this user: no stack, nothing to clean.
            return;
        }
        synchronized (userSpace.stack) {
            userSpace.stack.onProcessDied(record);
        }
    }

    @Override
    public RunningAppProcessInfo getRunningAppProcesses(String callerPackage, int userId) throws RemoteException {
        ActivityManager manager = (ActivityManager) ServiceCore.getInstance().getContext()
                .getSystemService(Context.ACTIVITY_SERVICE);
        List<ActivityManager.RunningAppProcessInfo> runningAppProcesses = manager == null ? null : manager.getRunningAppProcesses();
        Map<Integer, ActivityManager.RunningAppProcessInfo> runningProcessMap = new HashMap<>();
        if (runningAppProcesses != null) {
            for (ActivityManager.RunningAppProcessInfo runningProcess : runningAppProcesses) {
                if (runningProcess != null) {
                    runningProcessMap.put(runningProcess.pid, runningProcess);
                }
            }
        }
        List<ProcessRecord> packageProcessAsUser = BProcessManager.get().getPackageProcessAsUser(callerPackage, userId);

        RunningAppProcessInfo appProcessInfo = new RunningAppProcessInfo();
        if (packageProcessAsUser == null) {
            return appProcessInfo;
        }
        for (ProcessRecord processRecord : packageProcessAsUser) {
            if (processRecord == null || processRecord.info == null) {
                continue;
            }
            ActivityManager.RunningAppProcessInfo runningAppProcessInfo = runningProcessMap.get(processRecord.pid);
            if (runningAppProcessInfo != null) {
                runningAppProcessInfo.processName = processRecord.processName;
                // 真实进程属于宿主包（xin.micro.blackboxa64），pkgList 里也是宿主包。
                // guest（典型：QQ/MSF）会按 pkgList/进程名找同应用的兄弟进程，所以这里
                // 一并换成 guest 包名；uid 保持真实的宿主 uid —— 调用方 Binder 拿到的
                // 就是宿主 uid，只有两者一致 MSF 的来源校验才能通过。
                runningAppProcessInfo.pkgList = new String[]{processRecord.info.packageName};
                appProcessInfo.appProcessInfoList.add(runningAppProcessInfo);
            }
        }
        return appProcessInfo;
    }

    @Override
    public RunningServiceInfo getRunningServices(String callerPackage, int userId) throws RemoteException {
        UserSpace userSpace = getOrCreateSpaceLocked(userId);
        return userSpace.activeServices.getRunningServiceInfo(callerPackage, userId);
    }

    @Override
    public void scheduleBroadcastReceiver(Intent intent, PendingResultData pendingResultData, int userId) throws RemoteException {
        List<ResolveInfo> resolves = pms.queryBroadcastReceivers(intent, GET_META_DATA, null, userId);

        if (resolves.isEmpty()) {
            pendingResultData.build().finish();
            Slog.d(TAG, "scheduleBroadcastReceiver empty");
            return;
        }
        broadcastManager.sendBroadcast(pendingResultData);
        for (ResolveInfo resolve : resolves) {
            ProcessRecord processRecord = BProcessManager.get().findProcessRecord(
                    resolve.activityInfo.packageName, 
                    resolve.activityInfo.processName, 
                    userId);
            if (processRecord != null) {
                ReceiverData data = new ReceiverData();
                data.intent = intent;
                data.activityInfo = resolve.activityInfo;
                data.data = pendingResultData;
                try {
                    processRecord.client.scheduleReceiver(data);
                } catch (RemoteException e) {
                    Slog.e(TAG, "scheduleReceiver error", e);
                }
            }
        }
    }

    @Override
    public void finishBroadcast(PendingResultData data) throws RemoteException {
        broadcastManager.finishBroadcast(data);
    }

    @Override
    public String getCallingPackage(IBinder token, int userId) throws RemoteException {
        return readWithStackLocked(userId, stack -> stack.getCallingPackage(token, userId));
    }

    @Override
    public IBinder createActivityRecord(Intent intent, android.content.pm.ActivityInfo info, int userId)
            throws RemoteException {
        return readWithStackLocked(userId, stack -> stack.createActivityRecord(intent, info, userId));
    }

    @Override
    public String getPackageForToken(IBinder token, int userId) throws RemoteException {
        return readWithStackLocked(userId, stack -> stack.getPackageForToken(token, userId));
    }

    @Override
    public ComponentName getTaskTopActivity(int taskId, int userId) throws RemoteException {
        return readWithStackLocked(userId, stack -> stack.getTaskTopActivity(taskId, userId));
    }

    @Override
    public ComponentName getTaskBaseActivity(int taskId, int userId) throws RemoteException {
        return readWithStackLocked(userId, stack -> stack.getTaskBaseActivity(taskId, userId));
    }

    @Override
    public ComponentName getCallingActivity(IBinder token, int userId) throws RemoteException {
        return readWithStackLocked(userId, stack -> stack.getCallingActivity(token, userId));
    }

    @Override
    public void getIntentSender(IBinder target, String packageName, int uid, int userId) {
        UserSpace userSpace = getOrCreateSpaceLocked(userId);
        synchronized (userSpace.intentSenderRecords) {
            PendingIntentRecord record = new PendingIntentRecord();
            record.uid = uid;
            record.packageName = packageName;
            userSpace.intentSenderRecords.put(target, record);
        }
    }

    @Override
    public String getPackageForIntentSender(IBinder target, int userId) throws RemoteException {
        PendingIntentRecord record = findIntentSenderRecord(target, userId);
        return record != null ? record.packageName : null;
    }

    @Override
    public int getUidForIntentSender(IBinder target, int userId) throws RemoteException {
        PendingIntentRecord record = findIntentSenderRecord(target, userId);
        return record != null ? record.uid : -1;
    }

    private PendingIntentRecord findIntentSenderRecord(IBinder target, int userId) {
        UserSpace userSpace = getOrCreateSpaceLocked(userId);
        synchronized (userSpace.intentSenderRecords) {
            return userSpace.intentSenderRecords.get(target);
        }
    }

    @Override
    public void stopServiceToken(ComponentName className, IBinder token, int userId) throws RemoteException {
        runWithServiceLocked(userId, services -> services.stopServiceToken(className, token, userId));
    }

    @Override
    public void onStartCommand(Intent intent, int userId) throws RemoteException {
        runWithServiceLocked(userId, services -> services.onStartCommand(intent, userId));
    }

    @Override
    public UnbindRecord onServiceUnbind(Intent proxyIntent, int userId) throws RemoteException {
        return readWithServiceLocked(userId, services -> services.onServiceUnbind(proxyIntent, userId));
    }

    @Override
    public void onServiceDestroy(Intent proxyIntent, int userId) throws RemoteException {
        runWithServiceLocked(userId, services -> services.onServiceDestroy(proxyIntent, userId));
    }

    @Override
    public int stopService(Intent intent, String resolvedType, int userId) throws RemoteException {
        return readWithServiceLocked(userId, services -> services.stopService(intent, resolvedType, userId));
    }

    @Override
    public Intent bindService(Intent service, IBinder binder, String resolvedType, int userId) throws RemoteException {
        return readWithServiceLocked(userId, services -> services.bindService(service, binder, resolvedType, userId));
    }

    @Override
    public void unbindService(IBinder binder, int userId) throws RemoteException {
        runWithServiceLocked(userId, services -> services.unbindService(binder, userId));
    }

    @Override
    public ClientConfig initProcess(String packageName, String processName, int userId) throws RemoteException {
        ProcessRecord processRecord = BProcessManager.get().startProcessIfNeedLocked(packageName, processName, userId,
                -1, Binder.getCallingUid(), Binder.getCallingPid());
        if (processRecord == null)
            return null;
        return processRecord.getClientConfig();
    }

    @Override
    public void restartProcess(String packageName, String processName, int userId) throws RemoteException {
        BProcessManager.get().restartProcess(packageName, processName, userId);
    }

    @Override
    public void startActivity(Intent intent, int userId) throws RemoteException {
        runWithStackLocked(userId, stack -> stack.startActivityLocked(userId, intent, null, null, null, -1, -1, null));
    }

    @Override
    public int startActivityAms(int userId, Intent intent, String resolvedType, IBinder resultTo, String resultWho,
            int requestCode, int flags, Bundle options) throws RemoteException {
        return readWithStackLocked(userId,
                stack -> stack.startActivityLocked(userId, intent, resolvedType, resultTo, resultWho, requestCode,
                        flags, options));
    }

    @Override
    public int startActivities(int userId, Intent[] intent, String[] resolvedType, IBinder resultTo, Bundle options)
            throws RemoteException {
        return readWithStackLocked(userId,
                stack -> stack.startActivitiesLocked(userId, intent, resolvedType, resultTo, options));
    }

    @Override
    public void systemReady() {
        broadcastManager.startup();
    }
}