package xin.micro.blackboxa;

import android.content.Context;
import android.util.Log;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;

/**
 * 控制入口的落盘工具：把「命令结果」「广播送达」「进程启动」三类事实写到 shell 能直接读的地方。
 *
 * <p>存在的理由：{@code am broadcast} 只打印 {@code Broadcast completed: result=N}，
 * 而这个输出同时对应好几种完全不同的故障 —— 接收者没匹配上 / 进程冷启动超时被打断 /
 * 接收者跑了但没写结果 / 进程初始化就崩了。命令行无法区分，logcat 又要手动抓，
 * 所以把证据落到磁盘，事后用 {@code adb pull} 一眼分清：</p>
 *
 * <pre>
 * /sdcard/Android/data/&lt;pkg&gt;/files/control-api/last.json      最近一次命令结果（含 result / time）
 * /sdcard/Android/data/&lt;pkg&gt;/files/control-api/history.log   命令流水（追加）
 * /sdcard/Android/data/&lt;pkg&gt;/files/control-api/delivery.log  onReceive 进入记录（证明广播确实送到了）
 * /sdcard/Android/data/&lt;pkg&gt;/files/control-api/startup.log   进程初始化阶段与失败栈
 * </pre>
 *
 * <p>同样的内容在应用私有目录 {@code files/control-api/} 下再存一份 —— 外部目录在
 * 少数 ROM 上可能因存储未挂载而不可用，私有目录那份至少能被 {@code run-as} 拿到。</p>
 *
 * <p><b>为什么 delivery.log 和 startup.log 必须分开：</b>如果只有 {@code last.json}
 * 为空，无法判断是「广播根本没到」还是「到了但进程在干正事之前就死了」。有了这两份，
 * 三种情况的特征互不相同：</p>
 * <ul>
 *   <li>delivery.log 无新行 + startup.log 无新行 ⇒ 进程没被拉起来（清单/权限/包可见性）；</li>
 *   <li>delivery.log 有新行 + last.json 没更新 ⇒ 广播到了，工作线程被 ANR 收尾打断或崩溃；</li>
 *   <li>startup.log 有异常栈 ⇒ 引擎初始化失败，进程在 onReceive 之前就死了。</li>
 * </ul>
 */
final class ControlApiStore {

    private static final String TAG = "ControlApi";

    /** 落盘子目录名（私有 files/ 与外部 files/ 下同名）。 */
    static final String DIR_NAME = "control-api";

    private static final String FILE_LAST = "last.json";
    private static final String FILE_HISTORY = "history.log";
    private static final String FILE_DELIVERY = "delivery.log";
    private static final String FILE_STARTUP = "startup.log";

    /** 日志超过这个大小就整份丢弃重来，避免无限增长。 */
    private static final long MAX_LOG_BYTES = 512 * 1024L;

    private ControlApiStore() {
    }

    /** 记录一次命令结果（覆盖 {@code last.json}，追加 {@code history.log}）。 */
    static void recordResult(Context context, int code, String json) {
        long time = System.currentTimeMillis();
        String payload = "time=" + time + "\nresult=" + code + "\n" + json + "\n";
        String line = time + " result=" + code + " " + json + "\n";
        try {
            for (File dir : dirs(context)) {
                writeAtomic(new File(dir, FILE_LAST), payload);
                append(new File(dir, FILE_HISTORY), line);
            }
        } catch (Throwable error) {
            Log.w(TAG, "Unable to persist result", error);
        }
    }

    /**
     * 记录「广播已进入 onReceive」。
     *
     * <p>写在 {@code goAsync()} 之后、把活交给工作线程之前 —— 只要这一行出现，
     * 就说明清单匹配、权限校验、进程启动全都过了，问题在后面。</p>
     */
    static void recordDelivery(Context context, String line) {
        appendToAll(context, FILE_DELIVERY, System.currentTimeMillis() + " " + line + "\n");
    }

    /** 记录一条进程启动阶段（正常进展也记，便于确认卡在哪一步）。 */
    static void recordStartupLine(Context context, String line) {
        appendToAll(context, FILE_STARTUP, System.currentTimeMillis() + " " + line + "\n");
    }

    /**
     * 记录一次进程初始化失败（附栈）。
     *
     * <p>这是控制入口能自救的关键：{@link App#onCreate()} 里 BlackBox 引擎初始化
     * 一旦抛异常，整个进程会在任何 {@code BroadcastReceiver} 被调用之前就死掉，
     * 广播结果只能是 {@code result=0} 无 data —— 那时唯一能留下的线索就是这条记录。</p>
     */
    static void recordStartupFailure(Context context, String stage, Throwable error) {
        StringBuilder builder = new StringBuilder();
        builder.append(System.currentTimeMillis()).append(" ").append(stage).append(": ");
        builder.append(error == null ? "(null)" : error.toString());
        builder.append('\n');
        if (error != null) {
            for (StackTraceElement element : error.getStackTrace()) {
                builder.append("    at ").append(element).append('\n');
            }
        }
        appendToAll(context, FILE_STARTUP, builder.toString());
    }

    private static void appendToAll(Context context, String name, String line) {
        try {
            for (File dir : dirs(context)) {
                append(new File(dir, name), line);
            }
        } catch (Throwable error) {
            Log.w(TAG, "Unable to append " + name, error);
        }
    }

    /** 私有目录在前、外部目录在后；两个都可能为空（磁盘满 / 存储未挂载）。 */
    private static File[] dirs(Context context) {
        if (context == null) {
            return new File[0];
        }
        File internal = null;
        try {
            internal = ensure(new File(context.getFilesDir(), DIR_NAME));
        } catch (Throwable error) {
            // attachBaseContext 阶段 getFilesDir() 在个别 ROM 上会抛，
            // 这时宁可丢这一条日志也不能把宿主启动流程带崩
            Log.w(TAG, "Internal state dir unavailable", error);
        }
        File external = null;
        try {
            File base = context.getExternalFilesDir(null);
            if (base != null) {
                external = ensure(new File(base, DIR_NAME));
            }
        } catch (Throwable error) {
            Log.w(TAG, "External state dir unavailable", error);
        }
        if (internal != null && external != null) {
            return new File[]{internal, external};
        }
        if (internal != null) {
            return new File[]{internal};
        }
        if (external != null) {
            return new File[]{external};
        }
        return new File[0];
    }

    private static File ensure(File dir) {
        try {
            if (dir.isDirectory() || dir.mkdirs()) {
                return dir;
            }
            Log.w(TAG, "Unable to create state dir: " + dir);
        } catch (Throwable error) {
            Log.w(TAG, "Unable to create state dir: " + dir, error);
        }
        return null;
    }

    /** 先写临时文件再改名，避免 shell 恰好读到写了一半的内容。 */
    private static void writeAtomic(File target, String content) {
        File temp = new File(target.getParentFile(), target.getName() + ".tmp");
        try (FileOutputStream output = new FileOutputStream(temp)) {
            output.write(content.getBytes(StandardCharsets.UTF_8));
            output.flush();
        } catch (IOException error) {
            Log.w(TAG, "Unable to write " + target, error);
            temp.delete();
            return;
        }
        if (!temp.renameTo(target)) {
            Log.w(TAG, "Unable to replace " + target);
            temp.delete();
        }
    }

    private static void append(File target, String line) {
        if (target.length() > MAX_LOG_BYTES) {
            target.delete();
        }
        try (FileOutputStream output = new FileOutputStream(target, true)) {
            output.write(line.getBytes(StandardCharsets.UTF_8));
        } catch (IOException error) {
            Log.w(TAG, "Unable to append " + target, error);
        }
    }

    /** {@code /proc/self/cmdline} 的第一段，即当前进程名（区分主进程与 {@code :p0} 等子进程）。 */
    static String processName() {
        byte[] buffer = new byte[256];
        try (FileInputStream input = new FileInputStream("/proc/self/cmdline")) {
            int count = input.read(buffer);
            if (count > 0) {
                int end = 0;
                while (end < count && buffer[end] != 0) {
                    end++;
                }
                return new String(buffer, 0, end, StandardCharsets.UTF_8);
            }
        } catch (Throwable ignored) {
            // 读不到就算了，调用方的其他字段仍然可用
        }
        return "";
    }
}
