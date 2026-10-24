package xin.micro.blackbox.server;

import android.app.ActivityManager;
import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.os.Binder;
import android.os.Bundle;
import android.os.IBinder;
import android.os.RemoteException;
import android.util.Log;

import java.io.File;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.atomic.AtomicInteger;

import xin.micro.blackbox.client.IBClient;
import xin.micro.blackbox.client.StubManifest;
import xin.micro.blackbox.entity.ClientConfig;
import xin.micro.blackbox.server.am.BActivityManagerService;
import xin.micro.blackbox.server.notification.BNotificationManagerService;
import xin.micro.blackbox.server.pm.BPackageManagerService;
import xin.micro.blackbox.server.user.BUserHandle;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.Slog;
import xin.micro.blackbox.utils.compat.ApplicationThreadCompat;
import xin.micro.blackbox.utils.compat.BundleCompat;
import xin.micro.blackbox.utils.provider.ProviderCall;

/**
 * Created by Milk on 4/2/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class BProcessManager {
    public static final String TAG = "VProcessManager";

    public static BProcessManager sVProcessManager = new BProcessManager();
    private Map<Integer, Map<String, ProcessRecord>> mProcessMap = new HashMap<>();
    //    private Map<String, ProcessRecord> mProcessMap = new HashMap<>();
    private final List<ProcessRecord> mPidsSelfLocked = new ArrayList<>();

    private final Object mProcessLock = new Object();
    private AtomicInteger mProcess = new AtomicInteger(0);

    public static BProcessManager get() {
        return sVProcessManager;
    }

    public ProcessRecord startProcessIfNeedLocked(String packageName, String processName, int userId, int vpid, int callingUid, int callingPid) {
        runProcessGC();
        ApplicationInfo info = BPackageManagerService.get().getApplicationInfo(packageName, 0, userId);
        if (info == null)
            return null;
        ProcessRecord app;
        int vuid = BUserHandle.getUid(userId, BPackageManagerService.get().getAppId(packageName));
        Map<String, ProcessRecord> vProcess = mProcessMap.get(vuid);

        if (vProcess == null) {
            vProcess = new HashMap<>();
        }
        synchronized (mProcessLock) {
            if (vpid == -1) {
                app = vProcess.get(processName);
                if (app != null) {
                    if (app.initLock != null) {
                        app.initLock.block();
                    }
                    if (app.client != null) {
                        return app;
                    }
                }
                vpid = getUsingVPidL();
                Slog.d(TAG, "init vUid = " + vuid + ", vPid = " + vpid);
            }
            if (vpid == -1) {
                throw new RuntimeException("No processes available");
            }
//            if (app != null) {
//                Slog.w(TAG, "remove invalid process record: " + app.processName);
//                mProcessMap.remove(app.processName);
//                mPidsSelfLocked.remove(app);
//            }
            app = new ProcessRecord(info, processName, 0, vpid, callingUid);
            app.uid = vuid;
            app.vuid = vuid;
            app.userId = userId;
            app.baseVUid = BUserHandle.getAppId(info.uid);

            vProcess.put(processName, app);
            mPidsSelfLocked.add(app);

            mProcessMap.put(app.vuid, vProcess);
            if (!initProcessL(app)) {
                //init process fail
                vProcess.remove(processName);
                mPidsSelfLocked.remove(app);
                app = null;
            } else {
                app.pid = getPid(ProcessCore.getInstance().getContext(), StubManifest.getProcessName(app.vpid));
            }
        }
        return app;
    }

    private int getUsingVPidL() {
        ActivityManager manager = (ActivityManager) ProcessCore.getInstance().getContext().getSystemService(Context.ACTIVITY_SERVICE);
        List<ActivityManager.RunningAppProcessInfo> runningAppProcesses = manager.getRunningAppProcesses();
        for (int i = 0; i < StubManifest.FREE_COUNT; i++) {
            boolean using = false;
            for (ProcessRecord processRecord : mPidsSelfLocked) {
                if (processRecord.vpid == i) {
                    using = true;
                    break;
                }
            }
            if (using)
                continue;
            return i;
        }
        return -1;
    }

    public void restartProcess(String packageName, String processName, int userId) {
        synchronized (mProcessLock) {
            int callingUid = Binder.getCallingUid();
            int callingPid = Binder.getCallingPid();
            ProcessRecord app;
            synchronized (mProcessLock) {
                app = findProcessByPid(callingPid);
            }
            if (app == null) {
                String stubProcessName = getProcessName(ProcessCore.getInstance().getContext(), callingPid);
                int vpid = parseVPid(stubProcessName);
                startProcessIfNeedLocked(packageName, processName, userId, vpid, callingUid, callingPid);
            }
        }
    }

    private int parseVPid(String stubProcessName) {
        String prefix;
        if (stubProcessName == null) {
            return -1;
        } else {
            prefix = ProcessCore.getInstance().getHostPackageName() + ":p";
        }
        if (stubProcessName.startsWith(prefix)) {
            try {
                return Integer.parseInt(stubProcessName.substring(prefix.length()));
            } catch (NumberFormatException e) {
                // ignore
            }
        }
        return -1;
    }

    private void runProcessGC() {
        // todo
    }

    private boolean initProcessL(ProcessRecord record) {
        Log.d(TAG, "initProcess: " + record.processName);
        ClientConfig clientConfig = record.getClientConfig();
        Bundle bundle = new Bundle();
        bundle.putParcelable("_VM_|_client_config_", clientConfig);
        Bundle init = ProviderCall.callSafely(record.getProviderAuthority(), "_VM_|_init_process_", null, bundle);
        IBinder client = BundleCompat.getBinder(init, "_VM_|_client_");
        if (client == null || !client.isBinderAlive()) {
            return false;
        }
        attachClientL(record, client);
        return true;
    }

    private void attachClientL(final ProcessRecord app, final IBinder client) {
        IBClient ivClient = IBClient.Stub.asInterface(client);
        if (ivClient == null) {
            app.kill();
            return;
        }
        try {
            client.linkToDeath(new IBinder.DeathRecipient() {
                @Override
                public void binderDied() {
                    Log.d(TAG, "Client Died: " + app.processName);
                    client.unlinkToDeath(this, 0);
                    // binder 死亡本身不含死因，向 AMS 查询该 pid 的 ApplicationExitInfo
                    // （native crash / lmkd / 自杀 / 外部 SIGKILL），异步执行。
                    GuestExitReport.report(app.processName, app.pid);
                    onProcessDie(app);
                }
            }, 0);
        } catch (RemoteException e) {
            e.printStackTrace();
        }
        app.client = ivClient;
        try {
            app.appThread = ApplicationThreadCompat.asInterface(ivClient.getActivityThread());
        } catch (RemoteException e) {
            e.printStackTrace();
        }
        app.initLock.open();
    }

    public void onProcessDie(ProcessRecord record) {
        synchronized (mProcessLock) {
            record.kill();
            Map<String, ProcessRecord> remove = mProcessMap.remove(record.vuid);
            if (remove != null)
                remove.remove(record.processName);
            mPidsSelfLocked.remove(record);
            BNotificationManagerService.get().deletePackageNotification(record.getPackageName(), record.userId);
        }
        // 进程死亡时框架不会给 ActivityStack 发任何 destroy 回调，留下的 ActivityRecord 会一直
        // 被当成"还活着"，下一次点击图标就会命中 "already in front, skip" 而毫无反应。
        // 注意必须在 mProcessLock 之外调用：ActivityStack 会反过来查询进程存活状态。
        try {
            BActivityManagerService.get().onProcessDied(record);
        } catch (Throwable e) {
            Log.w(TAG, "onProcessDie: failed to clean activity stack of " + record.processName, e);
        }
    }

    /**
     * Tells whether the given record is still the live process this manager tracks. Identity based:
     * a restarted process always owns a new {@link ProcessRecord}.
     */
    public boolean isProcessAlive(ProcessRecord record) {
        if (record == null) {
            return false;
        }
        synchronized (mPidsSelfLocked) {
            for (ProcessRecord processRecord : mPidsSelfLocked) {
                if (processRecord == record) {
                    return true;
                }
            }
        }
        // The list is rebuilt wholesale in a few places (it is cleared and refilled while holding
        // mPidsSelfLocked), so a missing entry does not prove the process is gone. The kernel is the
        // only authority left: a vanished /proc entry means the pid was reaped.
        return record.pid > 0 && new File("/proc/" + record.pid).exists();
    }

    public ProcessRecord findProcessRecord(String packageName, String processName, int userId) {
        synchronized (mProcessLock) {
            int appId = BPackageManagerService.get().getAppId(packageName);
            int vuid = BUserHandle.getUid(userId, appId);
            Map<String, ProcessRecord> processRecordMap = mProcessMap.get(vuid);
            if (processRecordMap == null)
                return null;
            return processRecordMap.get(processName);
        }
    }

    public void killAllByPackageName(String packageName) {
        synchronized (mProcessLock) {
            synchronized (mPidsSelfLocked) {
                List<ProcessRecord> tmp = new ArrayList<>(mPidsSelfLocked);
                int appId = BPackageManagerService.get().getAppId(packageName);
                for (ProcessRecord processRecord : mPidsSelfLocked) {
                    int appId1 = BUserHandle.getAppId(processRecord.vuid);
                    if (appId == appId1) {
                        mProcessMap.remove(processRecord.vuid);
                        tmp.remove(processRecord);
                        processRecord.kill();
                    }
                }
                mPidsSelfLocked.clear();
                mPidsSelfLocked.addAll(tmp);
            }
        }
    }

    public void killPackageAsUser(String packageName, int userId) {
        synchronized (mProcessLock) {
            int vuid = BUserHandle.getUid(userId, BPackageManagerService.get().getAppId(packageName));
            Map<String, ProcessRecord> process = mProcessMap.get(vuid);
            if (process == null)
                return;
            for (ProcessRecord value : process.values()) {
                value.kill();
            }
            mProcessMap.remove(vuid);
        }
    }


    public int getUserIdByCallingPid(int callingPid) {
        synchronized (mProcessLock) {
            ProcessRecord callingProcess = BProcessManager.get().findProcessByPid(callingPid);
            if (callingProcess == null) {
                return 0;
            }
            return callingProcess.userId;
        }
    }

    public ProcessRecord findProcessByPid(int pid) {
        synchronized (mPidsSelfLocked) {
            for (ProcessRecord processRecord : mPidsSelfLocked) {
                if (processRecord.pid == pid)
                    return processRecord;
            }
            return null;
        }
    }

    private static String getProcessName(Context context, int pid) {
        String processName = null;
        ActivityManager am = (ActivityManager) context.getSystemService(Context.ACTIVITY_SERVICE);
        for (ActivityManager.RunningAppProcessInfo info : am.getRunningAppProcesses()) {
            if (info.pid == pid) {
                processName = info.processName;
                break;
            }
        }
        if (processName == null) {
            throw new RuntimeException("processName = null");
        }
        return processName;
    }

    public static int getPid(Context context, String processName) {
        try {
            ActivityManager manager = (ActivityManager) context.getSystemService(Context.ACTIVITY_SERVICE);
            List<ActivityManager.RunningAppProcessInfo> runningAppProcesses = manager.getRunningAppProcesses();
            for (ActivityManager.RunningAppProcessInfo runningAppProcess : runningAppProcesses) {
                if (runningAppProcess.processName.equals(processName)) {
                    return runningAppProcess.pid;
                }
            }
        } catch (Throwable e) {
            e.printStackTrace();
        }
        return -1;
    }

  public List<ProcessRecord> getPackageProcessAsUser(String packageName, int userId) {
    synchronized (mProcessMap) {
      int buid = BUserHandle.getUid(userId, BPackageManagerService.get().getAppId(packageName));
      Map<String, ProcessRecord> process = mProcessMap.get(buid);
      if (process == null) return new ArrayList<>();
      return new ArrayList<>(process.values());
    }
  }
}
