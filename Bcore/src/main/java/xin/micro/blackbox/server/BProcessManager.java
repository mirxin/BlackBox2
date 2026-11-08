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
 *
 * <p>虚拟进程表。{@link #mProcessMap} 与 {@link #mPidsSelfLocked} 是同一次写入维护的两份索引
 * （前者按 vuid 分组的具名进程，后者按创建顺序的平表），**必须共用 {@link #mProcessLock}**：
 * 历史上两个索引各用一把锁，一次 remove 只拿其中一把，导致两者可以永久不一致（平表里留着
 * 已经被干掉的记录，{@code killAllByPackageName} 又按平表重建映射）。</p>
 */
public class BProcessManager {
    public static final String TAG = "BProcessManager";

    private static final BProcessManager sInstance = new BProcessManager();

    /**
     * vuid -> processName -> record。
     */
    private final Map<Integer, Map<String, ProcessRecord>> mProcessMap = new HashMap<>();
    private final List<ProcessRecord> mPidsSelfLocked = new ArrayList<>();
    private final Object mProcessLock = new Object();

    public static BProcessManager get() {
        return sInstance;
    }

    /**
     * 为一个还没起来的虚拟进程分配 vpid 并落地到进程表，返回的 record 已经带有真实的 pid。
     *
     * @param vpid 已知的 vpid（从 stub 进程名解析出来），传 -1 表示由本方法分配空闲槽位
     */
    public ProcessRecord startProcessIfNeedLocked(String packageName, String processName, int userId, int vpid, int callingUid, int callingPid) {
        ApplicationInfo info = BPackageManagerService.get().getApplicationInfo(packageName, 0, userId);
        if (info == null) {
            return null;
        }
        int vuid = BUserHandle.getUid(userId, BPackageManagerService.get().getAppId(packageName));
        ProcessRecord app;
        synchronized (mProcessLock) {
            Map<String, ProcessRecord> vProcess = mProcessMap.get(vuid);
            if (vProcess == null) {
                vProcess = new HashMap<>();
                mProcessMap.put(vuid, vProcess);
            }

            if (vpid < 0) {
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
            if (vpid < 0) {
                throw new RuntimeException("No processes available");
            }

            app = new ProcessRecord(info, processName, 0, vpid, callingUid);
            app.uid = vuid;
            app.vuid = vuid;
            app.userId = userId;
            app.baseVUid = BUserHandle.getAppId(info.uid);

            vProcess.put(processName, app);
            mPidsSelfLocked.add(app);

            if (!initProcessL(app)) {
                // init process fail
                vProcess.remove(processName);
                mPidsSelfLocked.remove(app);
                return null;
            }
            app.pid = getPid(ProcessCore.getInstance().getContext(), StubManifest.getProcessName(app.vpid));
            return app;
        }
    }

    /**
     * 找一个未被占用的 vpid 槽位（{@code 0 .. StubManifest.FREE_COUNT-1}）。
     *
     * <p>用一张布尔位图替代原来的「对每个槽位线性扫一遍进程表」（O(FREE_COUNT × N)）。</p>
     */
    private int getUsingVPidL() {
        boolean[] used = new boolean[StubManifest.FREE_COUNT];
        for (ProcessRecord record : mPidsSelfLocked) {
            if (record.vpid >= 0 && record.vpid < used.length) {
                used[record.vpid] = true;
            }
        }
        for (int i = 0; i < used.length; i++) {
            if (!used[i]) {
                return i;
            }
        }
        return -1;
    }

    public void restartProcess(String packageName, String processName, int userId) {
        int callingUid = Binder.getCallingUid();
        int callingPid = Binder.getCallingPid();
        if (findProcessByPid(callingPid) != null) {
            return;
        }
        // startProcessIfNeedLocked 自己会加锁，这里不能再套一层 mProcessLock：
        // 原来的双层 synchronized 是同一把锁，纯属重复加锁，且把 getProcessName 的系统调用
        // 一起关在锁里。
        String stubProcessName = getProcessName(ProcessCore.getInstance().getContext(), callingPid);
        int vpid = parseVPid(stubProcessName);
        startProcessIfNeedLocked(packageName, processName, userId, vpid, callingUid, callingPid);
    }

    private int parseVPid(String stubProcessName) {
        if (stubProcessName == null) {
            return -1;
        }
        String prefix = ProcessCore.getInstance().getHostPackageName() + ":p";
        if (stubProcessName.startsWith(prefix)) {
            try {
                return Integer.parseInt(stubProcessName.substring(prefix.length()));
            } catch (NumberFormatException ignored) {
                // stub 进程名不是 :pN 的形态，交给调用方分配槽位
            }
        }
        return -1;
    }

    private boolean initProcessL(ProcessRecord record) {
        Log.d(TAG, "initProcess: " + record.processName);
        ClientConfig clientConfig = record.getClientConfig();
        Bundle bundle = new Bundle();
        bundle.putParcelable("_VM_|_client_config_", clientConfig);
        Bundle init = ProviderCall.callSafely(record.getProviderAuthority(), "_VM_|_init_process_", null, bundle);//这个代码会直接触发vapp的attach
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
            Map<String, ProcessRecord> processes = mProcessMap.get(record.vuid);
            if (processes != null) {
                processes.remove(record.processName);
                if (processes.isEmpty()) {
                    mProcessMap.remove(record.vuid);
                }
            }
            mPidsSelfLocked.remove(record);
        }
        BNotificationManagerService.get().deletePackageNotification(record.getPackageName(), record.userId);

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
        synchronized (mProcessLock) {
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
            return processRecordMap == null ? null : processRecordMap.get(processName);
        }
    }

    public void killAllByPackageName(String packageName) {
        int appId = BPackageManagerService.get().getAppId(packageName);
        synchronized (mProcessLock) {
            List<ProcessRecord> dying = new ArrayList<>();
            for (ProcessRecord record : mPidsSelfLocked) {
                if (BUserHandle.getAppId(record.vuid) == appId) {
                    dying.add(record);
                }
            }
            for (ProcessRecord record : dying) {
                Map<String, ProcessRecord> processes = mProcessMap.get(record.vuid);
                if (processes != null) {
                    processes.remove(record.processName);
                    if (processes.isEmpty()) {
                        mProcessMap.remove(record.vuid);
                    }
                }
                mPidsSelfLocked.remove(record);
            }
            // kill 会走 binder/signal，放在锁外做，避免持有进程表锁等系统调用。
            for (ProcessRecord record : dying) {
                record.kill();
            }
        }
    }

    public void killPackageAsUser(String packageName, int userId) {
        int vuid = BUserHandle.getUid(userId, BPackageManagerService.get().getAppId(packageName));
        synchronized (mProcessLock) {
            Map<String, ProcessRecord> processes = mProcessMap.remove(vuid);
            if (processes == null) {
                return;
            }
            mPidsSelfLocked.removeAll(processes.values());
            for (ProcessRecord record : processes.values()) {
                record.kill();
            }
        }
    }

    public int getUserIdByCallingPid(int callingPid) {
        ProcessRecord callingProcess = findProcessByPid(callingPid);
        return callingProcess == null ? 0 : callingProcess.userId;
    }

    public ProcessRecord findProcessByPid(int pid) {
        synchronized (mProcessLock) {
            for (ProcessRecord processRecord : mPidsSelfLocked) {
                if (processRecord.pid == pid) {
                    return processRecord;
                }
            }
            return null;
        }
    }

    /**
     * 按 vpid（虚拟进程槽位号）查进程记录。
     *
     * <p>vpid 是 native 侧唯一的身份键：被 exec 的子孙进程没有自己的进程记录，但它们
     * 继承同一个 vpid，所以 service 只要按 vpid 就能查到它属于哪个虚拟应用、该用哪套
     * 目录前缀。同一时刻 vpid 在 {@link #mPidsSelfLocked} 里唯一（见
     * {@link #getUsingVPidL()}）。</p>
     */
    public ProcessRecord findProcessByVpid(int vpid) {
        if (vpid < 0) {
            return null;
        }
        synchronized (mProcessLock) {
            for (ProcessRecord processRecord : mPidsSelfLocked) {
                if (processRecord.vpid == vpid) {
                    return processRecord;
                }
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
        int buid = BUserHandle.getUid(userId, BPackageManagerService.get().getAppId(packageName));
        synchronized (mProcessLock) {
            Map<String, ProcessRecord> process = mProcessMap.get(buid);
            return process == null ? new ArrayList<ProcessRecord>() : new ArrayList<>(process.values());
        }
    }
}
