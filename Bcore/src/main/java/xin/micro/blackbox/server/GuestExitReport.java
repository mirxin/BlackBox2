package xin.micro.blackbox.server;

import android.os.Build;
import android.util.Log;

import java.io.ByteArrayOutputStream;
import java.io.Closeable;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;

import xin.micro.blackbox.share.process.ProcessCore;

/**
 * 访客进程死亡后，把“真正的死因”写进 logcat。
 *
 * <p>{@code IBinder.DeathRecipient} 只能告诉我们“进程没了”，不携带任何原因：
 * 被 AMS 判定为 native crash（SIGSEGV/SIGBUS）、被 lmkd 因低内存杀掉、自己调用
 * {@code System.exit()}、还是被外部 SIGKILL，从 binder 死亡回调里完全看不出来，
 * 现场只能看到一行 {@code Client Died}。排查“游戏加载到一半就退出”时，缺的正是
 * 这条信息。</p>
 *
 * <p>宿主进程是访客进程的“父”命名空间（访客跑在
 * {@code <host>:p<N>} 这个属于宿主包名/uid 的进程里），所以宿主可以用
 * {@link android.app.ActivityManager#getHistoricalProcessExitReasons} 查到该 pid
 * 的退出记录：reason（EXIT_SELF / SIGNALED / CRASH_NATIVE / LOW_MEMORY …）、
 * status（信号编号）、pss/rss、描述，以及崩溃时的 trace。</p>
 *
 * <p>时序：AMS 是在 {@code waitpid()} 回收进程之后才写这条记录的，而 binder 死亡
 * 通常更早，所以这里带重试，短时间轮询几次再放弃。</p>
 */
public final class GuestExitReport {

    private static final String TAG = "VProcessManager";

    /** 崩溃 trace 可能很大，截断即可。 */
    private static final int MAX_TRACE_BYTES = 64 * 1024;
    private static final int MAX_ATTEMPTS = 15;
    private static final long RETRY_INTERVAL_MS = 200L;

    private GuestExitReport() {
    }

    /**
     * 异步上报访客进程退出原因。
     *
     * @param processName 访客进程名（用于区分多进程应用）
     * @param pid         该访客实际运行的宿主进程 pid
     */
    public static void report(final String processName, final int pid) {
        if (pid <= 0) {
            Log.w(TAG, "guest died: " + processName + " (pid unknown, no exit reason)");
            return;
        }
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R) {
            // ApplicationExitInfo 是 API 30 才有的；低版本上只能靠 tombstone。
            Log.w(TAG, "guest died: " + processName + " pid=" + pid
                    + " (exit reason unavailable on API " + Build.VERSION.SDK_INT + ")");
            return;
        }
        // 不能在 binder 线程上 sleep 重试，也不能阻塞 AMS 回调线程。
        Thread worker = new Thread(new Runnable() {
            @Override
            public void run() {
                Api30.queryWithRetry(processName, pid);
            }
        }, "bb-guest-exit");
        worker.setDaemon(true);
        worker.start();
    }

    /**
     * API 30+ 的查询实现单独放进内部类：这样在 API &lt; 30 的机器上，
     * 外层类被校验/加载时不会直接引用不存在的 {@code ApplicationExitInfo}。
     */
    private static final class Api30 {

        private Api30() {
        }

        static void queryWithRetry(String processName, int pid) {
            for (int attempt = 1; attempt <= MAX_ATTEMPTS; attempt++) {
                android.app.ApplicationExitInfo info = query(pid);
                if (info != null) {
                    log(processName, pid, info);
                    return;
                }
                try {
                    Thread.sleep(RETRY_INTERVAL_MS);
                } catch (InterruptedException e) {
                    Thread.currentThread().interrupt();
                    break;
                }
            }
            Log.w(TAG, "guest died: " + processName + " pid=" + pid
                    + " (no ApplicationExitInfo after " + MAX_ATTEMPTS
                    + " attempts; process may still be draining in AMS)");
        }

        private static android.app.ApplicationExitInfo query(int pid) {
            try {
                android.app.ActivityManager am = (android.app.ActivityManager)
                        ProcessCore.getInstance().getContext()
                                .getSystemService(android.content.Context.ACTIVITY_SERVICE);
                if (am == null) {
                    return null;
                }
                // packageName 必须是调用方（宿主）自己的包名：传访客包名会因为
                // “查询别人的退出记录”被 AMS 以 SecurityException 拒绝。
                String hostPackage = ProcessCore.getInstance().getContext().getPackageName();
                java.util.List<android.app.ApplicationExitInfo> infos =
                        am.getHistoricalProcessExitReasons(hostPackage, pid, 1);
                if (infos == null || infos.isEmpty()) {
                    return null;
                }
                return infos.get(0);
            } catch (Throwable t) {
                Log.w(TAG, "failed to query exit reason for pid " + pid, t);
                return null;
            }
        }

        private static void log(String processName, int pid, android.app.ApplicationExitInfo info) {
            int reason = info.getReason();
            int status = info.getStatus();
            StringBuilder sb = new StringBuilder(160);
            sb.append("guest died: process=").append(processName)
                    .append(" pid=").append(pid)
                    .append(" osName=").append(info.getProcessName())
                    .append(" reason=").append(reasonName(reason))
                    .append('(').append(reason).append(')');
            if (reason == android.app.ApplicationExitInfo.REASON_SIGNALED
                    || reason == android.app.ApplicationExitInfo.REASON_CRASH_NATIVE) {
                sb.append(" status=").append(status)
                        .append('(').append(signalName(status)).append(')');
            } else {
                sb.append(" status=").append(status);
            }
            sb.append(" pss=").append(info.getPss())
                    .append(" rss=").append(info.getRss())
                    .append(" importance=").append(info.getImportance())
                    .append(" timestamp=").append(info.getTimestamp())
                    .append(" desc=").append(info.getDescription());
            Log.e(TAG, sb.toString());
            dumpTrace(info);
        }

        private static void dumpTrace(android.app.ApplicationExitInfo info) {
            InputStream in = null;
            try {
                in = info.getTraceInputStream();
                if (in == null) {
                    Log.w(TAG, "exit-trace unavailable (null stream) for pid " + info.getPid());
                    return;
                }
                ByteArrayOutputStream buffer = new ByteArrayOutputStream();
                byte[] chunk = new byte[4096];
                int read;
                while (buffer.size() < MAX_TRACE_BYTES
                        && (read = in.read(chunk)) > 0) {
                    buffer.write(chunk, 0, read);
                }
                String text = new String(buffer.toByteArray(), StandardCharsets.UTF_8);
                for (String line : text.split("\n")) {
                    if (!line.isEmpty()) {
                        Log.i(TAG, "exit-trace| " + line);
                    }
                }
            } catch (Throwable t) {
                Log.w(TAG, "exit-trace unavailable for pid " + info.getPid(), t);
            } finally {
                closeQuietly(in);
            }
        }

        private static void closeQuietly(Closeable closeable) {
            if (closeable == null) {
                return;
            }
            try {
                closeable.close();
            } catch (Throwable ignored) {
            }
        }

        private static String reasonName(int reason) {
            switch (reason) {
                case android.app.ApplicationExitInfo.REASON_EXIT_SELF:
                    return "EXIT_SELF";
                case android.app.ApplicationExitInfo.REASON_SIGNALED:
                    return "SIGNALED";
                case android.app.ApplicationExitInfo.REASON_LOW_MEMORY:
                    return "LOW_MEMORY(lmkd)";
                case android.app.ApplicationExitInfo.REASON_CRASH:
                    return "CRASH(java)";
                case android.app.ApplicationExitInfo.REASON_CRASH_NATIVE:
                    return "CRASH_NATIVE";
                case android.app.ApplicationExitInfo.REASON_ANR:
                    return "ANR";
                case android.app.ApplicationExitInfo.REASON_INITIALIZATION_FAILURE:
                    return "INITIALIZATION_FAILURE";
                case android.app.ApplicationExitInfo.REASON_PERMISSION_CHANGE:
                    return "PERMISSION_CHANGE";
                case android.app.ApplicationExitInfo.REASON_EXCESSIVE_RESOURCE_USAGE:
                    return "EXCESSIVE_RESOURCE_USAGE";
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
                case android.app.ApplicationExitInfo.REASON_UNKNOWN:
                default:
                    return "UNKNOWN";
            }
        }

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
                case 16:
                    return "SIGSTKFLT";
                case 17:
                    return "SIGCHLD";
                case 18:
                    return "SIGCONT";
                case 19:
                    return "SIGSTOP";
                case 20:
                    return "SIGTSTP";
                case 21:
                    return "SIGTTIN";
                case 22:
                    return "SIGTTOU";
                case 23:
                    return "SIGURG";
                case 24:
                    return "SIGXCPU";
                case 25:
                    return "SIGXFSZ";
                case 26:
                    return "SIGVTALRM";
                case 27:
                    return "SIGPROF";
                case 28:
                    return "SIGWINCH";
                case 29:
                    return "SIGIO";
                case 30:
                    return "SIGPWR";
                case 31:
                    return "SIGSYS";
                default:
                    return "SIG?" + signal;
            }
        }
    }
}
