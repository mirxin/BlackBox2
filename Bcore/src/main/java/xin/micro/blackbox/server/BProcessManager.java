package xin.micro.blackbox.server;

import android.app.ActivityManager;
import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.os.Binder;
import android.os.Bundle;
import android.os.ConditionVariable;
import android.os.IBinder;
import android.os.RemoteException;
import android.text.TextUtils;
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
 *
 * <h3>两类进程</h3>
 *
 * <ul>
 *   <li><b>虚拟应用主进程</b>（{@link ProcessRecord#isGuestRoot()}）：由宿主拉起某个
 *       {@code :pN} stub 进程，vpid 取自 {@code 0 .. StubManifest.FREE_COUNT-1}，同时进
 *       {@link #mProcessMap} 与 {@link #mPidsSelfLocked}。</li>
 *   <li><b>子孙进程</b>：虚拟应用自己 fork / exec 出来的进程，注册时上报父 vpid，由
 *       {@link #createChildProcess} 从 {@code StubManifest.CHILD_VPID_START} 起分配 vpid。
 *       它们没有 stub 组件，名字也可能与父进程相同，所以**只进
 *       {@link #mPidsSelfLocked}**，绝不进 {@link #mProcessMap}（否则会覆盖掉父进程的
 *       具名记录）。</li>
 * </ul>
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
     * 为一个还没起来的虚拟应用主进程分配 vpid 并落地到进程表，返回的 record 已经带有真实的 pid。
     *
     * @param vpid 已知的 vpid（从 stub 进程名解析出来），传 -1 表示由本方法分配空闲槽位
     */
    public ProcessRecord startProcessIfNeedLocked(String packageName, String processName, int userId, int vpid, int callingUid, int callingPid) {
        ApplicationInfo info = BPackageManagerService.get().getApplicationInfo(packageName, 0, userId);
        if (info == null) {
            return null;
        }
        int vuid = BUserHandle.getUid(userId, BPackageManagerService.get().getAppId(packageName));
        while (true) {
            ProcessRecord app;
            boolean creator;
            synchronized (mProcessLock) {
                Map<String, ProcessRecord> vProcess = mProcessMap.get(vuid);
                if (vProcess == null) {
                    vProcess = new HashMap<>();
                    mProcessMap.put(vuid, vProcess);
                }

                // vpid 明确时也要查已有记录：restartProcess 走的是这条路径（vpid 从 stub
                // 进程名解析出来），而同一个 :pN 可能已经登记过 —— 不复用就会为同一个槽位
                // 登记出两条 ProcessRecord，两条都在 mPidsSelfLocked 里，findProcessByVpid
                // 只能命中先来的那条，vpid 的唯一性也就没了。
                app = vpid < 0 ? vProcess.get(processName) : findByVpidLocked(vpid);
                if (app != null && !TextUtils.equals(app.processName, processName)) {
                    // 槽位被别的进程名占着：不能沿用这个 vpid，否则同一个槽位会登记两条记录。
                    app = null;
                    vpid = -1;
                }
                if (app != null && app.client != null) {
                    // 已 attach 完成：这里只读，锁内直接返回。
                    return app;
                }
                creator = app == null || !app.initializing;
                if (creator) {
                    if (app != null) {
                        // 陈旧记录：上一个初始化方放弃 / 崩溃了（initializing 已经落回 false，
                        // 或者失败路径根本没走到）。这条记录不会再有人唤醒，直接接管：
                        // 复用它的 vpid 与记录对象，换一把新的闸门，别让它永久卡住这个进程名。
                        Slog.w(TAG, "take over a stale record of " + processName
                                + " (vpid=" + app.vpid + ")");
                        ConditionVariable stale = app.initLock;
                        app.initLock = new ConditionVariable();
                        app.client = null;
                        app.appThread = null;
                        app.pid = 0;
                        // 还挂在旧闸门上的等待者必须放行：它们醒来后会看到 client 仍为
                        // null，于是重新进来，这一次读到的就是新闸门。
                        stale.open();
                    } else {
                        if (vpid < 0) {
                            vpid = getUsingVPidL();
                            Slog.d(TAG, "init vUid = " + vuid + ", vPid = " + vpid);
                        }
                        if (vpid < 0) {
                            throw new RuntimeException("No processes available");
                        }
                        app = newRecordLocked(vProcess, info, processName, vuid, userId, vpid, callingUid);
                    }
                    app.initializing = true;
                }
            }

            if (!creator) {
                // 另一个调用者正在初始化同一个进程：**必须在 mProcessLock 之外等**。
                // 初始化会同步 bind 访客的 stub provider（initProcessL），而访客的
                // BClient.initProcess 又会调 VMCore.setVPID → native link 注册 →
                // :black 的 resolveByVpid → findProcessByVpid，需要的正是 mProcessLock。
                // 历史实现把 initLock.block() 放在锁内，于是这条链自锁：注册请求等锁，
                // 持锁者又在等注册回包，直到 native 侧 800ms 超时才放手（日志里的
                // "link-sock: request 1 to pid X timed out" + "monitor contention ...
                // for 3.012s"，冷启动白等 3 秒）。
                app.initLock.block();
                if (app.client != null) {
                    return app;
                }
                // 初始化失败（对方已经回滚并从表里摘掉记录）：重新走一遍，由本方法接管。
                Slog.w(TAG, "the initializer of " + processName + " gave up; retrying");
                continue;
            }

            // 慢操作全部在锁外：ProviderCall（同步 binder 到访客）、getRunningAppProcesses。
            // pid 由 initProcessL 内部落定（访客自报优先，系统枚举仅作回退）。
            //
            // 必须兜住异常：ProviderCall 只吞 IllegalAccessException，binder 层还可能抛
            // RuntimeException / SecurityException。异常直接冒出去的话 initializing 会
            // 永远停在 true，等在 initLock 上的调用者就再也没人被唤醒（历史实现里这也是
            // 一个"点了没反应"的来源）。
            boolean initialized;
            try {
                initialized = initProcessL(app);
            } catch (Throwable e) {
                Log.w(TAG, "initProcess: failed to attach " + processName, e);
                initialized = false;
            }
            if (!initialized) {
                rollback(app);
                return null;
            }
            return app;
        }
    }

    /** 登记一条新的虚拟应用主进程记录（调用方须持有 {@link #mProcessLock}）。 */
    private ProcessRecord newRecordLocked(Map<String, ProcessRecord> vProcess, ApplicationInfo info,
                                          String processName, int vuid, int userId, int vpid,
                                          int callingUid) {
        ProcessRecord app = new ProcessRecord(info, processName, vuid, vpid, callingUid);
        app.userId = userId;
        vProcess.put(processName, app);
        mPidsSelfLocked.add(app);
        return app;
    }

    /**
     * 为一个从虚拟应用派生出来的进程（{@code fork} / {@code exec}）分配 vpid 并登记。
     *
     * <p>这是「自 vmpreload 来的进程会提供父 vpid」那一侧的服务端实现：native 侧注册时
     * 只有一个父 vpid（它自己还没有身份），由本方法从子进程池里取一个空闲号，登记成一条
     * 子孙记录，再把生成的 clientconfig 回给那台进程。
     *
     * <p>记录只进 {@link #mPidsSelfLocked}：子孙进程没有 stub 组件，进程名也可能与父进程
     * 完全相同（{@code sh} 里再 {@code exec} 一个 {@code sh}），进 {@link #mProcessMap}
     * 会把父进程的具名记录顶掉。
     *
     * @param parentVpid 父进程的 vpid（native 侧上报，必然属于某个已登记的记录）
     * @param pid        子进程的真实 pid（来自 SO_PEERCRED，内核可信）
     * @return 新建的记录；父 vpid 查不到或池子已满时返回 null
     */
    public ProcessRecord createChildProcess(int parentVpid, int pid) {
        if (parentVpid < 0 || pid <= 0) {
            return null;
        }
        synchronized (mProcessLock) {
            ProcessRecord parent = findByVpidLocked(parentVpid);
            if (parent == null) {
                Slog.w(TAG, "no process record for the parent vpid " + parentVpid
                        + "; cannot register pid " + pid);
                return null;
            }
            // 同一个真实 pid 重新注册（重连 / fork 后换了 vpid）：先摘掉旧的下属记录，
            // 否则同一个进程会在平表里留下两条，子进程池也会被慢慢吃光。
            for (ProcessRecord existing : new ArrayList<>(mPidsSelfLocked)) {
                if (!existing.isGuestRoot() && existing.pid == pid) {
                    Slog.d(TAG, "replace the child record of pid " + pid
                            + " (old vpid=" + existing.vpid + ")");
                    mPidsSelfLocked.remove(existing);
                }
            }
            int vpid = getUsingChildVPidL();
            if (vpid < 0) {
                Slog.w(TAG, "the child vpid pool is exhausted; cannot register pid " + pid);
                return null;
            }
            ProcessRecord child = new ProcessRecord(parent.info, parent.processName,
                    parent.vuid, vpid, parent.callingVUid);
            child.userId = parent.userId;
            child.parentVpid = parentVpid;
            child.pid = pid;
            mPidsSelfLocked.add(child);
            Slog.d(TAG, "child process pid " + pid + " registered as vpid " + vpid
                    + " (parent vpid=" + parentVpid + ")");
            return child;
        }
    }

    /**
     * link 侧报告某个 pid 的注册已经断开。
     *
     * <p>子孙进程没有 binder 记录，{@code linkToDeath} 那条路（{@link #onProcessDie}）走不到
     * 它们身上，只能靠 link 的连接关闭事件来回收；否则子进程池会被每一条 {@code sh} 永久
     * 吃掉一格。虚拟应用主进程不在这里处理：它们的生命周期由 binder 死亡回调负责
     * （{@link #onProcessDie}），提前摘掉会让下一次 {@code startProcessIfNeedLocked}
     * 把一个还活着的 stub 进程再拉起一遍。
     */
    public void onLinkClientGone(int pid) {
        if (pid <= 0) {
            return;
        }
        List<ProcessRecord> dropped = new ArrayList<>();
        synchronized (mProcessLock) {
            for (ProcessRecord record : new ArrayList<>(mPidsSelfLocked)) {
                if (!record.isGuestRoot() && record.pid == pid) {
                    mPidsSelfLocked.remove(record);
                    dropped.add(record);
                }
            }
        }
        if (!dropped.isEmpty()) {
            Slog.d(TAG, "reclaimed " + dropped.size() + " child record(s) of pid " + pid);
        }
    }

    /** 初始化失败时把记录从两张索引里摘掉，并叫醒在 initLock 上等待的并发调用者。 */
    private void rollback(ProcessRecord app) {
        synchronized (mProcessLock) {
            removeIndexesLocked(app);
        }
        // 不 open 的话，等在 initLock 上的调用者会永远阻塞（失败路径历史上漏了这一下）。
        // initializing 必须先落回 false 再 open：等待方醒来后靠它判断这是"失败"而不是
        // "还在初始化"。
        app.initializing = false;
        app.initLock.open();
    }

    /** 从两张索引里摘掉一条记录（调用方须持有 {@link #mProcessLock}）。 */
    private void removeIndexesLocked(ProcessRecord record) {
        // 子孙进程不在 mProcessMap 里，而且它的 processName 可能与父进程同名 ——
        // 按 processName 去 remove 会把父进程的具名记录一起删掉。
        if (record.isGuestRoot()) {
            Map<String, ProcessRecord> processes = mProcessMap.get(record.vuid);
            if (processes != null) {
                processes.remove(record.processName);
                if (processes.isEmpty()) {
                    mProcessMap.remove(record.vuid);
                }
            }
        }
        mPidsSelfLocked.remove(record);
    }

    /**
     * 找一个未被占用的虚拟应用 vpid 槽位（{@code 0 .. StubManifest.FREE_COUNT-1}）。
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

    /**
     * 从子孙进程池（{@code StubManifest.CHILD_VPID_START} 起）取一个空闲 vpid。
     *
     * <p>池子没有上限常量：位图按「当前最大已用号 + 1」增长，实际只受进程表本身约束。
     * 与虚拟应用槽位分开之后，无论起多少个 {@code sh} 都不会挤掉下一个虚拟应用的
     * {@code :pN} 槽位。</p>
     */
    private int getUsingChildVPidL() {
        int highest = StubManifest.CHILD_VPID_START - 1;
        for (ProcessRecord record : mPidsSelfLocked) {
            if (record.vpid > highest) {
                highest = record.vpid;
            }
        }
        boolean[] used = new boolean[highest - StubManifest.CHILD_VPID_START + 2];
        for (ProcessRecord record : mPidsSelfLocked) {
            int offset = record.vpid - StubManifest.CHILD_VPID_START;
            if (offset >= 0 && offset < used.length) {
                used[offset] = true;
            }
        }
        for (int i = 0; i < used.length; i++) {
            if (!used[i]) {
                return StubManifest.CHILD_VPID_START + i;
            }
        }
        // 走不到：数组长度是「最高已用号 + 1」，最后一位必然空着。
        return StubManifest.CHILD_VPID_START + used.length;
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
        // pid 由访客在回包里自报（Process.myPid()）。回退时再走系统枚举：
        // getRunningAppProcesses() 在冷启动路径上是一次多余的 binder 往返 + 全进程扫描，
        // 而且 :pN 刚 fork 出来时还可能不在结果里。
        int reportedPid = init == null ? 0 : init.getInt("_VM_|_client_pid_", 0);
        record.pid = reportedPid > 0
                ? reportedPid
                : getPid(ProcessCore.getInstance().getContext(), StubManifest.getProcessName(record.vpid));
        if (!attachClientL(record, client)) {
            record.kill();
            return false;
        }
        return true;
    }

    private boolean attachClientL(final ProcessRecord app, final IBinder client) {
        IBClient ivClient = IBClient.Stub.asInterface(client);
        if (ivClient == null) {
            return false;
        }
        try {
            client.linkToDeath(new IBinder.DeathRecipient() {
                @Override
                public void binderDied() {
                    Log.d(TAG, "Client Died: " + app.processName);
                    client.unlinkToDeath(this, 0);
                    // binder 死亡本身不含死因，向 AMS 查询该 pid 的 ApplicationExitInfo
                    // （native crash / lmkd / 自杀 / 外部 SIGKILL），异步执行。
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
        // 先落 client / initializing，最后 open：等待方醒来时 app.client 必须已经可见，
        // 否则会看到"闸门开了但没 client"而误判成失败、再起一次 initProcessL。
        app.initializing = false;
        app.initLock.open();
        return true;
    }

    public void onProcessDie(ProcessRecord record) {
        synchronized (mProcessLock) {
            removeIndexesLocked(record);
        }
        // kill 走 link socket / signal，放锁外（本方法就在 binder 死亡回调的线程上，
        // 持锁做 IO 会把整张进程表一起拖住）。
        record.kill();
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
        List<ProcessRecord> dying = new ArrayList<>();
        synchronized (mProcessLock) {
            for (ProcessRecord record : mPidsSelfLocked) {
                if (BUserHandle.getAppId(record.vuid) == appId) {
                    dying.add(record);
                }
            }
            for (ProcessRecord record : dying) {
                removeIndexesLocked(record);
            }
        }
        // kill 走 link socket 请求（每次最多等 200ms）或 Process.killProcess，一律放锁外：
        // 放在锁内会把每次杀进程都变成对整张进程表的阻塞，而别人杀进程时
        // resolveByVpid / findProcessByPid 也就跟着排队。
        for (ProcessRecord record : dying) {
            record.kill();
        }
    }

    public void killPackageAsUser(String packageName, int userId) {
        int vuid = BUserHandle.getUid(userId, BPackageManagerService.get().getAppId(packageName));
        List<ProcessRecord> dying = new ArrayList<>();
        synchronized (mProcessLock) {
            mProcessMap.remove(vuid);
            // 子孙进程不在 mProcessMap 里，但它们的 vuid 与主进程相同，同样要跟着死。
            // 直接按平表挑选即可：主进程与子孙进程都在 mPidsSelfLocked 里，且不会重复。
            for (ProcessRecord record : mPidsSelfLocked) {
                if (record.vuid == vuid) {
                    dying.add(record);
                }
            }
            mPidsSelfLocked.removeAll(dying);
        }
        for (ProcessRecord record : dying) {
            record.kill();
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
     * 按 vpid（虚拟进程号）查进程记录。
     *
     * <p>vpid 是 native 侧唯一的身份键：注册上来的进程只报一个 vpid（主进程报自己的，
     * 子孙进程报父进程的），所以 service 只要按 vpid 就能查到它属于哪个虚拟应用、该用
     * 哪套目录前缀。同一时刻 vpid 在 {@link #mPidsSelfLocked} 里唯一（见
     * {@link #getUsingVPidL()} 与 {@link #getUsingChildVPidL()}）。</p>
     */
    public ProcessRecord findProcessByVpid(int vpid) {
        if (vpid < 0) {
            return null;
        }
        synchronized (mProcessLock) {
            return findByVpidLocked(vpid);
        }
    }

    /** {@link #findProcessByVpid} 的锁内版本（调用方须持有 {@link #mProcessLock}）。 */
    private ProcessRecord findByVpidLocked(int vpid) {
        for (ProcessRecord processRecord : mPidsSelfLocked) {
            if (processRecord.vpid == vpid) {
                return processRecord;
            }
        }
        return null;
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
