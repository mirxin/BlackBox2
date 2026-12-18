package xin.micro.blackbox.server;

import android.app.ActivityManager;
import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.os.Binder;
import android.os.Build;
import android.os.Bundle;
import android.os.ConditionVariable;
import android.os.IBinder;
import android.os.RemoteException;
import android.text.TextUtils;
import android.util.Log;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileNotFoundException;
import java.io.FileReader;
import java.io.IOException;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.Iterator;
import java.util.List;
import java.util.Map;

import xin.micro.blackbox.client.IBClient;
import xin.micro.blackbox.entity.ClientConfig;
import xin.micro.blackbox.server.am.BActivityManagerService;
import xin.micro.blackbox.server.notification.BNotificationManagerService;
import xin.micro.blackbox.server.pm.BPackageManagerService;
import xin.micro.blackbox.server.user.BUserHandle;
import xin.micro.blackbox.share.StubManifest;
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
 * <p>虚拟进程表。{@link #processMap} 与 {@link #pidsSelfLocked} 是同一次写入维护的两份索引
 * （前者按 vuid 分组的具名进程，后者按创建顺序的平表），**必须共用 {@link #processLock}**：
 * 历史上两个索引各用一把锁，一次 remove 只拿其中一把，导致两者可以永久不一致（平表里留着
 * 已经被干掉的记录，{@code killAllByPackageName} 又按平表重建映射）。</p>
 *
 * <h3>两类进程</h3>
 *
 * <ul>
 *   <li><b>虚拟应用主进程</b>（{@link ProcessRecord#isGuestRoot()}）：由宿主拉起某个
 *       {@code :pN} stub 进程，vpid 取自 {@code 0 .. StubManifest.FREE_COUNT-1}，同时进
 *       {@link #processMap} 与 {@link #pidsSelfLocked}。</li>
 *   <li><b>子孙进程</b>：虚拟应用自己 fork / exec 出来的进程，注册时上报父 vpid，由
 *       {@link #createChildProcess} 从 {@code StubManifest.CHILD_VPID_START} 起分配 vpid。
 *       它们没有 stub 组件，名字也可能与父进程相同，所以**只进
 *       {@link #pidsSelfLocked}**，绝不进 {@link #processMap}（否则会覆盖掉父进程的
 *       具名记录）。</li>
 * </ul>
 */
public class BProcessManager {
    public static final String TAG = "BProcessManager";

    private static final BProcessManager instance = new BProcessManager();

    /**
     * vuid -> processName -> record。
     */
    private final Map<Integer, Map<String, ProcessRecord>> processMap = new HashMap<>();
    private final List<ProcessRecord> pidsSelfLocked = new ArrayList<>();
    private final Object processLock = new Object();

    public static BProcessManager get() {
        return instance;
    }

    /**
     * 判断一条子孙记录对应的真实进程是否还活着。
     *
     * <p>不能借 {@link #isProcessAlive}：它会先在平表里认出这条记录并直接返回 true，
     * 而这里要问的恰恰是「表里这条记录对应的进程还在不在」。</p>
     *
     * <p>只看 {@code /proc/<pid>} 是否存在不够：进程退出时内核先关 fd（link socket 就是
     * 在那一刻断的），之后才被父进程 {@code wait} 掉；只要没被收尸，{@code /proc} 条目
     * 就一直留着。所以这里读 {@code /proc/<pid>/stat}，看最后一个 {@code ')'} 之后的
     * 状态位 —— 僵尸（{@code Z}）与已死（{@code X}）都算不在。</p>
     */
    private static boolean isChildProcessAlive(int pid) {
        if (pid <= 0) {
            return false;
        }
        try (BufferedReader reader = new BufferedReader(new FileReader("/proc/" + pid + "/stat"))) {
            String stat = reader.readLine();
            if (stat == null) {
                return false;
            }
            // 格式为 "pid (comm) state ..."，comm 里可能有空格和括号，只能从最后一个 ')' 数。
            int end = stat.lastIndexOf(')');
            if (end < 0 || end + 2 >= stat.length()) {
                return new File("/proc/" + pid).exists();
            }
            char state = stat.charAt(end + 2);
            return state != 'Z' && state != 'X';
        } catch (FileNotFoundException e) {
            return false;
        } catch (IOException e) {
            // 读不了不一定是没了（可能是被拦），保守地退回「/proc 条目是否还在」。
            return new File("/proc/" + pid).exists();
        }
    }

    /**
     * 进程已经死了之后，异步查询它的 {@code ApplicationExitInfo}（API 30+），只打日志、不参与
     * 生命周期处理。查不到 / 无权限 / 低版本都只降级为一条 debug/warn。
     */
    private static void logGuestExitReasonAsync(ProcessRecord record) {
        if (record == null || record.pid <= 0) {
            return;
        }
        final int pid = record.pid;
        final String processName = record.processName;
        final Thread worker = new Thread(() -> {
            try {
                if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R) {
                    return;
                }
                Context context = ServiceCore.getInstance().getContext();
                if (context == null) {
                    return;
                }
                ActivityManager am = (ActivityManager) context.getSystemService(
                        Context.ACTIVITY_SERVICE);
                if (am == null) {
                    return;
                }
                // AMS 的退出记录分两步完成：进程死时 KillHandler 先落一条 reason=UNKNOWN(0) 的记录，
                // 随后 zygote 的 SIGCHLD 才把 reason/status 补成 SIGNALED+SIGBUS/SEGV 等（旧版
                // guest died 行比 Client Died 晚约 200ms 就是这个原因）。按 pid 过滤在个别 ROM 上
                // 还会拿不到记录，所以用「包 + pid=0」取回再按 pid 匹配，并一直重试到 reason 不再是
                // UNKNOWN（或超时），不要抓到中间态的 UNKNOWN 就下结论。
                android.app.ApplicationExitInfo match = null;
                for (int attempt = 1; attempt <= 6; ++attempt) {
                    if (attempt > 1) {
                        Thread.sleep(attempt == 2 ? 150L
                                : attempt == 3 ? 250L
                                : attempt == 4 ? 400L
                                : attempt == 5 ? 700L : 1000L);
                    }
                    List<android.app.ApplicationExitInfo> history =
                            am.getHistoricalProcessExitReasons(context.getPackageName(), 0, 32);
                    if (history == null || history.isEmpty()) {
                        // 包名过滤查不到时按调用方 uid 再查一遍（null = 当前调用方）。
                        history = am.getHistoricalProcessExitReasons(null, 0, 32);
                    }
                    if (history == null) {
                        continue;
                    }
                    for (android.app.ApplicationExitInfo info : history) {
                        if (info.getPid() == pid) {
                            match = info;
                            break;
                        }
                    }
                    if (match == null && processName != null) {
                        for (android.app.ApplicationExitInfo info : history) {
                            if (processName.equals(info.getProcessName())) {
                                match = info;
                                break;
                            }
                        }
                    }
                    if (match != null && match.getReason() != 0) {
                        break;
                    }
                }
                if (match == null) {
                    Log.d(TAG, "exit-info: no record for pid " + pid + " (" + processName + ")");
                    return;
                }
                Log.i(TAG, "guest exit: process=" + processName + " pid=" + pid
                        + " osProcess=" + match.getProcessName()
                        + " reason=" + exitReasonName(match.getReason())
                        + "(" + match.getReason() + ")"
                        + " status=" + match.getStatus()
                        + (match.getReason() == android.app.ApplicationExitInfo.REASON_SIGNALED
                        ? "(" + signalName(match.getStatus()) + ")" : "")
                        + " desc=" + match.getDescription()
                        + " timestamp=" + match.getTimestamp());
                // 进程自己通过 ActivityManager.setProcessStateSummary() 留下的 128 字节以内的
                // 面包屑（dumpsys 只显示长度）。游戏/ACE 有时会写死因或阶段标记，原样打出来。
                final byte[] summary = match.getProcessStateSummary();
                if (summary != null && summary.length > 0) {
                    final StringBuilder hex = new StringBuilder(summary.length * 2);
                    final StringBuilder text = new StringBuilder(summary.length);
                    for (byte b : summary) {
                        hex.append(String.format("%02x", b & 0xff));
                        text.append(b >= 0x20 && b < 0x7f ? (char) b : '.');
                    }
                    Log.i(TAG, "guest exit state[" + summary.length + "]: hex=" + hex
                            + " ascii=" + text);
                }
            } catch (Throwable t) {
                Log.w(TAG, "exit-info query failed for pid " + pid + " (" + processName + ")", t);
            }
        }, "BProcessManager-exit-info");
        worker.setDaemon(true);
        worker.start();
    }

    private static String exitReasonName(int reason) {
        switch (reason) {
            case android.app.ApplicationExitInfo.REASON_EXIT_SELF:
                return "EXIT_SELF";
            case android.app.ApplicationExitInfo.REASON_SIGNALED:
                return "SIGNALED";
            case android.app.ApplicationExitInfo.REASON_LOW_MEMORY:
                return "LOW_MEMORY";
            case android.app.ApplicationExitInfo.REASON_CRASH:
                return "CRASH";
            case android.app.ApplicationExitInfo.REASON_CRASH_NATIVE:
                return "CRASH_NATIVE";
            case android.app.ApplicationExitInfo.REASON_ANR:
                return "ANR";
            case android.app.ApplicationExitInfo.REASON_INITIALIZATION_FAILURE:
                return "INIT_FAILURE";
            case android.app.ApplicationExitInfo.REASON_PERMISSION_CHANGE:
                return "PERMISSION_CHANGE";
            case android.app.ApplicationExitInfo.REASON_EXCESSIVE_RESOURCE_USAGE:
                return "EXCESSIVE_RESOURCE";
            case android.app.ApplicationExitInfo.REASON_USER_REQUESTED:
                return "USER_REQUESTED";
            case android.app.ApplicationExitInfo.REASON_USER_STOPPED:
                return "USER_STOPPED";
            case android.app.ApplicationExitInfo.REASON_DEPENDENCY_DIED:
                return "DEPENDENCY_DIED";
            case android.app.ApplicationExitInfo.REASON_OTHER:
                return "OTHER";
            case android.app.ApplicationExitInfo.REASON_FREEZER:
                return "FREEZER";
            case android.app.ApplicationExitInfo.REASON_PACKAGE_STATE_CHANGE:
                return "PACKAGE_STATE_CHANGE";
            case android.app.ApplicationExitInfo.REASON_PACKAGE_UPDATED:
                return "PACKAGE_UPDATED";
            default:
                return "UNKNOWN";
        }
    }

    /**
     * Linux signal 号 → 名字（只覆盖 ApplicationExitInfo.status 常见的 1..15）。
     */
    private static String signalName(int signal) {
        switch (signal) {
            case 1:
                return "SIGHUP";
            case 2:
                return "SIGINT";
            case 3:
                return "SIGQUIT";
            case 4:
                return "SIGILL";
            case 5:
                return "SIGTRAP";
            case 6:
                return "SIGABRT";
            case 7:
                return "SIGBUS";
            case 8:
                return "SIGFPE";
            case 9:
                return "SIGKILL";
            case 10:
                return "SIGUSR1";
            case 11:
                return "SIGSEGV";
            case 12:
                return "SIGUSR2";
            case 13:
                return "SIGPIPE";
            case 14:
                return "SIGALRM";
            case 15:
                return "SIGTERM";
            default:
                return "SIG" + signal;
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
            synchronized (processLock) {
                Map<String, ProcessRecord> vProcess = processMap.get(vuid);
                if (vProcess == null) {
                    vProcess = new HashMap<>();
                    processMap.put(vuid, vProcess);
                }

                // vpid 明确时也要查已有记录：restartProcess 走的是这条路径（vpid 从 stub
                // 进程名解析出来），而同一个 :pN 可能已经登记过 —— 不复用就会为同一个槽位
                // 登记出两条 ProcessRecord，两条都在 pidsSelfLocked 里，findProcessByVpid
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
                            vpid = getUsingVpidL();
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
                // 另一个调用者正在初始化同一个进程：**必须在 processLock 之外等**。
                // 初始化会同步 bind 访客的 stub provider（initProcessL），而访客的
                // BClient.initProcess 又会调 VMCore.native_setVpid → native link 注册 →
                // :black 的 resolveByVpid → findProcessByVpid，需要的正是 processLock。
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

    /**
     * 登记一条新的虚拟应用主进程记录（调用方须持有 {@link #processLock}）。
     */
    private ProcessRecord newRecordLocked(Map<String, ProcessRecord> vProcess, ApplicationInfo info,
                                          String processName, int vuid, int userId, int vpid,
                                          int callingUid) {
        ProcessRecord app = new ProcessRecord(info, processName, vuid, vpid, callingUid);
        app.userId = userId;
        vProcess.put(processName, app);
        pidsSelfLocked.add(app);
        return app;
    }

    /**
     * 为一个从虚拟应用派生出来的进程（{@code fork} / {@code exec}）分配 vpid 并登记。
     *
     * <p>这是「自 vmpreload 来的进程会提供父 vpid」那一侧的服务端实现：native 侧注册时
     * 只有一个父 vpid（它自己还没有身份），由本方法从子进程池里取一个空闲号，登记成一条
     * 子孙记录，再把生成的 clientconfig 回给那台进程。
     *
     * <p>记录只进 {@link #pidsSelfLocked}：子孙进程没有 stub 组件，进程名也可能与父进程
     * 完全相同（{@code sh} 里再 {@code exec} 一个 {@code sh}），进 {@link #processMap}
     * 会把父进程的具名记录顶掉。
     *
     * @param parentVpid 父进程的 vpid（native 侧上报，必然属于某个已登记的记录；
     *                   进程 {@code exec} 自己之后上报的会是它自己的 vpid）
     * @param pid        子进程的真实 pid（来自 SO_PEERCRED，内核可信）
     * @return 这条 pid 的子孙记录；确实认不出这个进程、父 vpid 也查不到，或池子已满时返回 null
     */
    public ProcessRecord createChildProcess(int parentVpid, int pid) {
        if (parentVpid < 0 || pid <= 0) {
            return null;
        }
        synchronized (processLock) {
            sweepDeadChildRecordsLocked();
            // 同一个真实 pid 已经登记过：能对上身份就原样复用，不再另开一条记录。
            //
            // {@code exec} 不改 pid，所以死讯先到、注册后到的次序下平表里还留着原来那条；
            // 另一种次序下旧连接关上时进程还没退出，{@link #onLinkClientGone} 也会把它留下。
            // 两种情况下这次注册都来自同一个进程，沿用原记录（连同原来的 vpid 与父 vpid）
            // 才是对的 —— 重新分配号会让同一个进程在表里出现两条，子进程池也会被每次
            // {@code exec} 吃掉一格。
            //
            // 只有这次上报的父号能对上这条记录才复用：
            //   * 等于记录自己的 vpid —— exec 之后 {@code BOX_VPID} 已被上一代镜像改写成
            //     它自己的 vpid，新镜像是把这个号当父号报上来的（日志里满屏的
            //     {@code parent vpid=100} 全是这种）；
            //   * 等于记录里登记的父 vpid —— 同一条连接断了又重连。
            // 对不上说明内核把这个 pid 回收给了另一条进程链，必须换成新记录。
            ProcessRecord existing = findChildByPidLocked(pid);
            if (existing != null
                    && (existing.vpid == parentVpid || existing.parentVpid == parentVpid)) {
                Slog.d(TAG, "child process pid " + pid + " re-registered as vpid "
                        + existing.vpid + " (parent vpid=" + existing.parentVpid + ")");
                return existing;
            }
            ProcessRecord parent = findByVpidLocked(parentVpid);
            if (parent == null) {
                Slog.w(TAG, "no process record for the parent vpid " + parentVpid
                        + "; cannot register pid " + pid);
                return null;
            }
            int vpid = getUsingChildVpidL();
            if (vpid < 0) {
                Slog.w(TAG, "the child vpid pool is exhausted; cannot register pid " + pid);
                return null;
            }
            // 登记确实能成，才把同 pid 的旧记录换掉：上面任何一步失败时它可能还是唯一
            // 认得这个进程的凭据，先删掉就再也回不来了。
            if (existing != null) {
                Slog.d(TAG, "replace the child record of pid " + pid
                        + " (old vpid=" + existing.vpid + ")");
                pidsSelfLocked.remove(existing);
            }
            ProcessRecord child = new ProcessRecord(parent.info, parent.processName,
                    parent.vuid, vpid, parent.callingVuid);
            child.userId = parent.userId;
            child.parentVpid = parentVpid;
            child.pid = pid;
            pidsSelfLocked.add(child);
            Slog.d(TAG, "child process pid " + pid + " registered as vpid " + vpid
                    + " (parent vpid=" + parentVpid + ")");
            return child;
        }
    }

    /**
     * 按真实 pid 找一条子孙记录（调用方须持有 {@link #processLock}）。
     */
    private ProcessRecord findChildByPidLocked(int pid) {
        for (ProcessRecord record : pidsSelfLocked) {
            if (!record.isGuestRoot() && record.pid == pid) {
                return record;
            }
        }
        return null;
    }

    /**
     * 收掉内核里已经不存在的子孙记录（调用方须持有 {@link #processLock}）。
     *
     * <p>{@link #onLinkClientGone} 在进程还活着时不能回收记录（那是 {@code exec} 的中途），
     * 但这样的进程也可能在 socket 关闭之后才真正退出 —— 那时不会再有任何回调，只能靠
     * 后续的注册 / 断开事件顺手扫一遍，否则记录与 vpid 会一直占着。</p>
     *
     * <p>只看子孙记录：虚拟应用主进程的存活由 binder 死亡回调负责，贸然摘掉会让下一次
     * {@link #startProcessIfNeedLocked} 把一个还活着的 stub 进程再拉起一遍。</p>
     *
     * <p>顺带说明为什么这里的读 {@code /proc} 可以放在 {@link #processLock} 里：它只是一次
     * 内核态读取（不经过 binder、不经过 link socket、也不碰 {@code initLock}），而
     * §5.7G 那条「锁内不许有慢调用」针对的是同步 binder / provider / socket 往返。
     * 子孙记录数量级只有个位数，整段成本在微秒级。</p>
     */
    private void sweepDeadChildRecordsLocked() {
        int reclaimed = 0;
        // 按身份逐个摘：ProcessRecord.equals 是「同值即相等」，用它做批量删除可能把
        // 另一条恰好同值的记录一起摘掉。
        for (Iterator<ProcessRecord> it = pidsSelfLocked.iterator(); it.hasNext(); ) {
            ProcessRecord record = it.next();
            if (record.isGuestRoot() || isChildProcessAlive(record.pid)) {
                continue;
            }
            it.remove();
            reclaimed++;
        }
        if (reclaimed > 0) {
            Slog.d(TAG, "reclaimed " + reclaimed + " child record(s) whose process is gone");
        }
    }

    /**
     * link 侧报告某个 pid 的连接已经断开。
     *
     * <p>子孙进程没有 binder 记录，{@code linkToDeath} 那条路（{@link #onProcessDie}）走不到
     * 它们身上，只能靠 link 的连接关闭事件来回收；否则子进程池会被每一条 {@code sh} 永久
     * 吃掉一格。虚拟应用主进程不在这里处理：它们的生命周期由 binder 死亡回调负责
     * （{@link #onProcessDie}），提前摘掉会让下一次 {@code startProcessIfNeedLocked}
     * 把一个还活着的 stub 进程再拉起一遍。
     *
     * <p>但「连接断开」不等于「进程退出」：进程 {@code exec} 自己时，上一代镜像的
     * link socket 会随 {@code SOCK_CLOEXEC} 关闭，服务端照样读到 EOF 并回调到这里，
     * 而进程本身活得好好的、几毫秒后就会带着新镜像重新注册。这时把记录摘掉，新镜像
     * 就再也认不回自己的身份了 —— 它上报的父 vpid 正是刚才被摘掉的那个号
     * （{@code BOX_VPID} 由上一代镜像按自己的 vpid 写入），于是父记录查不到、注册
     * 被拒、退避重试、一路白等到 bootstrap 超时，启动期就是这样把主线程拖到被系统
     * 判定无响应的。
     *
     * <p>所以这里只回收**进程确实已经不在**的记录：{@code /proc/<pid>} 还在就说明这是
     * exec 的中途，记录必须留着等新镜像来复用。真退出之后没有回调可依赖，那份记录由
     * {@link #createChildProcess} 里的 {@link #sweepDeadChildRecordsLocked} 顺手收掉。
     */
    public void onLinkClientGone(int pid) {
        if (pid <= 0) {
            return;
        }
        // 先看内核再决定摘不摘：exec 会保留 pid 和进程本身，socket 却一定会关；
        // 真退出时进程要么已经没了、要么停在僵尸态等着被收尸。
        final boolean alive = isChildProcessAlive(pid);
        int dropped = 0;
        boolean kept = false;
        synchronized (processLock) {
            if (alive) {
                // 进程还在：这条断开只是 exec 中途换镜像，记录必须留着。
                kept = findChildByPidLocked(pid) != null;
            } else {
                // 按身份逐个摘：equals 是同值语义，批量 remove 可能误伤另一条记录。
                for (Iterator<ProcessRecord> it = pidsSelfLocked.iterator(); it.hasNext(); ) {
                    ProcessRecord record = it.next();
                    if (record.isGuestRoot() || record.pid != pid) {
                        continue;
                    }
                    it.remove();
                    dropped++;
                }
            }
            // 这条连接之后才真正退出的进程不会再有回调，顺手把那些记录一并收掉，
            // 免得它们和各自的 vpid 一直占着表。
            sweepDeadChildRecordsLocked();
        }
        if (kept) {
            Slog.d(TAG, "link of pid " + pid + " dropped while the process is alive"
                    + " (exec); kept its records");
        }
        if (dropped > 0) {
            Slog.d(TAG, "reclaimed " + dropped + " child record(s) of pid " + pid);
        }
    }

    /**
     * 初始化失败时把记录从两张索引里摘掉，并叫醒在 initLock 上等待的并发调用者。
     */
    private void rollback(ProcessRecord app) {
        synchronized (processLock) {
            removeIndexesLocked(app);
        }
        // 不 open 的话，等在 initLock 上的调用者会永远阻塞（失败路径历史上漏了这一下）。
        // initializing 必须先落回 false 再 open：等待方醒来后靠它判断这是"失败"而不是
        // "还在初始化"。
        app.initializing = false;
        app.initLock.open();
    }

    /**
     * 从两张索引里摘掉一条记录（调用方须持有 {@link #processLock}）。
     */
    private void removeIndexesLocked(ProcessRecord record) {
        // 子孙进程不在 processMap 里，而且它的 processName 可能与父进程同名 ——
        // 按 processName 去 remove 会把父进程的具名记录一起删掉。
        if (record.isGuestRoot()) {
            Map<String, ProcessRecord> processes = processMap.get(record.vuid);
            if (processes != null) {
                processes.remove(record.processName);
                if (processes.isEmpty()) {
                    processMap.remove(record.vuid);
                }
            }
        }
        pidsSelfLocked.remove(record);
    }

    /**
     * 找一个未被占用的虚拟应用 vpid 槽位（{@code 0 .. StubManifest.FREE_COUNT-1}）。
     *
     * <p>用一张布尔位图替代原来的「对每个槽位线性扫一遍进程表」（O(FREE_COUNT × N)）。</p>
     */
    private int getUsingVpidL() {
        boolean[] used = new boolean[StubManifest.FREE_COUNT];
        for (ProcessRecord record : pidsSelfLocked) {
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
    private int getUsingChildVpidL() {
        int highest = StubManifest.CHILD_VPID_START - 1;
        for (ProcessRecord record : pidsSelfLocked) {
            if (record.vpid > highest) {
                highest = record.vpid;
            }
        }
        boolean[] used = new boolean[highest - StubManifest.CHILD_VPID_START + 2];
        for (ProcessRecord record : pidsSelfLocked) {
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
        // startProcessIfNeedLocked 自己会加锁，这里不能再套一层 processLock：
        // 原来的双层 synchronized 是同一把锁，纯属重复加锁，且把 getProcessName 的系统调用
        // 一起关在锁里。
        String stubProcessName = getProcessName(ServiceCore.getInstance().getContext(), callingPid);
        int vpid = parseVpid(stubProcessName);
        startProcessIfNeedLocked(packageName, processName, userId, vpid, callingUid, callingPid);
    }

    private int parseVpid(String stubProcessName) {
        if (stubProcessName == null) {
            return -1;
        }
        String prefix = ServiceCore.getInstance().getHostPackageName() + ":p";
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
                : getPid(ServiceCore.getInstance().getContext(), StubManifest.getProcessName(record.vpid));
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
        synchronized (processLock) {
            removeIndexesLocked(record);
        }
        // binder 死亡本身不带死因；异步向 AMS 要 ApplicationExitInfo，打清楚是 native crash、
        // 自杀、lmkd 还是外部 SIGKILL。旧版日志里的 "reason=SIGNALED status=11(SIGSEGV)" 就是
        // 这类信息；缺了它，日志只剩 "Client Died" 和本类自己补发的 SIGKILL，容易被误读成
        // "被框架杀掉"。
        logGuestExitReasonAsync(record);
        // kill 走 link socket / signal，放锁外（本方法就在 binder 死亡回调的线程上，
        // 持锁做 IO 会把整张进程表一起拖住）。
        record.kill();
        BNotificationManagerService.get().deletePackageNotification(record.getPackageName(), record.userId);

        // 进程死亡时框架不会给 ActivityStack 发任何 destroy 回调，留下的 ActivityRecord 会一直
        // 被当成"还活着"，下一次点击图标就会命中 "already in front, skip" 而毫无反应。
        // 注意必须在 processLock 之外调用：ActivityStack 会反过来查询进程存活状态。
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
        synchronized (processLock) {
            for (ProcessRecord processRecord : pidsSelfLocked) {
                if (processRecord == record) {
                    return true;
                }
            }
        }
        // The list is rebuilt wholesale in a few places (it is cleared and refilled while holding
        // pidsSelfLocked), so a missing entry does not prove the process is gone. The kernel is the
        // only authority left: a vanished /proc entry means the pid was reaped.
        return record.pid > 0 && new File("/proc/" + record.pid).exists();
    }

    public ProcessRecord findProcessRecord(String packageName, String processName, int userId) {
        synchronized (processLock) {
            int appId = BPackageManagerService.get().getAppId(packageName);
            int vuid = BUserHandle.getUid(userId, appId);
            Map<String, ProcessRecord> processRecordMap = processMap.get(vuid);
            return processRecordMap == null ? null : processRecordMap.get(processName);
        }
    }

    public void killAllByPackageName(String packageName) {
        int appId = BPackageManagerService.get().getAppId(packageName);
        List<ProcessRecord> dying = new ArrayList<>();
        synchronized (processLock) {
            for (ProcessRecord record : pidsSelfLocked) {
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
        synchronized (processLock) {
            processMap.remove(vuid);
            // 子孙进程不在 processMap 里，但它们的 vuid 与主进程相同，同样要跟着死。
            // 直接按平表挑选即可：主进程与子孙进程都在 pidsSelfLocked 里，且不会重复。
            for (ProcessRecord record : pidsSelfLocked) {
                if (record.vuid == vuid) {
                    dying.add(record);
                }
            }
            pidsSelfLocked.removeAll(dying);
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
        synchronized (processLock) {
            for (ProcessRecord processRecord : pidsSelfLocked) {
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
     * 哪套目录前缀。同一时刻 vpid 在 {@link #pidsSelfLocked} 里唯一（见
     * {@link #getUsingVpidL()} 与 {@link #getUsingChildVpidL()}）。</p>
     */
    public ProcessRecord findProcessByVpid(int vpid) {
        if (vpid < 0) {
            return null;
        }
        synchronized (processLock) {
            return findByVpidLocked(vpid);
        }
    }

    /**
     * {@link #findProcessByVpid} 的锁内版本（调用方须持有 {@link #processLock}）。
     */
    private ProcessRecord findByVpidLocked(int vpid) {
        for (ProcessRecord processRecord : pidsSelfLocked) {
            if (processRecord.vpid == vpid) {
                return processRecord;
            }
        }
        return null;
    }

    public List<ProcessRecord> getPackageProcessAsUser(String packageName, int userId) {
        int buid = BUserHandle.getUid(userId, BPackageManagerService.get().getAppId(packageName));
        synchronized (processLock) {
            Map<String, ProcessRecord> process = processMap.get(buid);
            return process == null ? new ArrayList<ProcessRecord>() : new ArrayList<>(process.values());
        }
    }
}
