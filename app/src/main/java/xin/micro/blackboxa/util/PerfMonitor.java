package xin.micro.blackboxa.util;

import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.graphics.Color;
import android.graphics.PixelFormat;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.BatteryManager;
import android.os.Build;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import android.os.SystemClock;
import android.provider.Settings;
import android.util.Log;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.WindowManager;
import android.widget.TextView;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.InputStreamReader;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Locale;

/**
 * 屏幕顶部居中的性能监测悬浮窗：显示「综合 CPU 占用 + CPU 温度」，格式固定为 {@code [xx%,xx°C]}。
 *
 * <p>只在宿主进程内运行，用一个 {@code TYPE_APPLICATION_OVERLAY} 窗口贴在屏幕顶端居中；
 * 因为需要悬浮窗权限，{@link #start(Context)} 在权限缺失时直接返回 false，由调用方提示用户授权。
 * 采样放在独立 HandlerThread 上（每秒一次），UI 更新回主线程，避免读 /proc 与 /sys 卡住主线程。</p>
 */
public final class PerfMonitor {

    private static final String TAG = "PerfMonitor";

    /** 与设置页 {@code SwitchPreferenceCompat} 的 key 保持一致。 */
    public static final String PREF_KEY = "perf_monitor";

    private static final long SAMPLE_INTERVAL_MS = 1000L;
    private static final long THERMAL_RESCAN_MS = 5000L;
    private static final long CPU_IDLE_RESCAN_MS = 5000L;
    private static final String THERMAL_ROOT = "/sys/class/thermal";

    /** 温度相关关键字：命中这些 type 的热区优先当作 CPU 温度。 */
    private static final String[] CPU_THERMAL_HINTS = {
            "cpu", "soc", "tsens", "ap", "big", "little", "cluster", "core", "gpu"
    };

    /** 明显不是 CPU 的热区关键字，只在没有候选时才退而求其次。 */
    private static final String[] NON_CPU_THERMAL_HINTS = {
            "battery", "charger", "usb", "pa_", "skin", "quiet", "wlan", "modem", "nfc", "flash"
    };

    private static PerfMonitor sInstance;

    private final Context appContext;
    private final WindowManager windowManager;
    private final Handler mainHandler = new Handler(Looper.getMainLooper());

    // samplerThread/samplerHandler/attached 会被任意线程读写（start/stop 可能从非主线程来）
    private volatile HandlerThread samplerThread;
    private volatile Handler samplerHandler;

    private TextView textView;
    private WindowManager.LayoutParams layoutParams;
    private volatile boolean attached;

    // /proc/stat 回退路径用
    private long lastTotalTicks = -1L;
    private long lastIdleTicks = -1L;

    // cpuidle 主路径：每核的 idle 状态 time 文件路径、上一次累计空闲时间与该次采样时间戳
    private List<String[]> cpuIdlePaths = new ArrayList<>();
    private long lastCpuIdleScanMs = -CPU_IDLE_RESCAN_MS;
    private long[] lastCoreIdleUs = new long[0];
    private long[] lastCoreStampUs = new long[0];
    // 平滑后的占用率，-1 表示还没有有效样本
    private int lastCpuPercent = -1;

    private List<String> thermalPaths = new ArrayList<>();
    private long lastThermalScanUptime = -THERMAL_RESCAN_MS;

    private final Runnable sampleTask = new Runnable() {
        @Override
        public void run() {
            final int cpu = sampleCpuUsage();
            final double temp = sampleTemperature();
            mainHandler.post(() -> updateText(cpu, temp));
            Handler handler = samplerHandler;
            if (handler != null) {
                handler.postDelayed(this, SAMPLE_INTERVAL_MS);
            }
        }
    };

    private PerfMonitor(Context appContext) {
        this.appContext = appContext;
        this.windowManager = (WindowManager) appContext.getSystemService(Context.WINDOW_SERVICE);
    }

    /**
     * 启动监测悬浮窗。缺少悬浮窗权限或窗口添加失败时返回 false。
     * 可以在任意线程调用。
     */
    public static synchronized boolean start(Context context) {
        Context app = context.getApplicationContext();
        if (!canDrawOverlays(app)) {
            Log.w(TAG, "start ignored: no overlay permission");
            return false;
        }
        if (sInstance == null) {
            sInstance = new PerfMonitor(app);
        }
        return sInstance.attach();
    }

    /** 关闭监测悬浮窗。可以在任意线程调用。 */
    public static synchronized void stop() {
        if (sInstance != null) {
            sInstance.detach();
        }
    }

    /** 当前是否已挂到屏幕上。 */
    public static synchronized boolean isRunning() {
        return sInstance != null && sInstance.attached;
    }

    public static boolean canDrawOverlays(Context context) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.M) {
            return true;
        }
        try {
            return Settings.canDrawOverlays(context);
        } catch (Throwable error) {
            Log.w(TAG, "canDrawOverlays failed", error);
            return false;
        }
    }

    private boolean attach() {
        if (attached) {
            return true;
        }
        if (windowManager == null) {
            return false;
        }
        // 启动采样线程
        if (samplerThread == null) {
            lastTotalTicks = -1L;
            lastIdleTicks = -1L;
            lastCoreIdleUs = new long[0];
            lastCoreStampUs = new long[0];
            lastCpuPercent = -1;
            samplerThread = new HandlerThread("PerfMonitorSampler");
            samplerThread.start();
            samplerHandler = new Handler(samplerThread.getLooper());
            samplerHandler.post(sampleTask);
        }
        final boolean[] ok = {false};
        Runnable add = () -> {
            if (attached) {
                ok[0] = true;
                return;
            }
            try {
                if (textView == null) {
                    textView = createTextView();
                    layoutParams = createLayoutParams();
                }
                windowManager.addView(textView, layoutParams);
                attached = true;
                ok[0] = true;
            } catch (Throwable error) {
                attached = false;
                Log.w(TAG, "add overlay failed", error);
            }
        };
        if (Looper.myLooper() == Looper.getMainLooper()) {
            add.run();
        } else {
            mainHandler.post(add);
            // 异步添加时先按成功返回，真正失败会在日志里体现
            ok[0] = true;
        }
        return ok[0];
    }

    private void detach() {
        Runnable remove = () -> {
            if (textView != null && attached && windowManager != null) {
                try {
                    windowManager.removeView(textView);
                } catch (Throwable error) {
                    Log.w(TAG, "remove overlay failed", error);
                }
            }
            attached = false;
        };
        if (Looper.myLooper() == Looper.getMainLooper()) {
            remove.run();
        } else {
            mainHandler.post(remove);
        }
        HandlerThread thread = samplerThread;
        samplerThread = null;
        samplerHandler = null;
        if (thread != null) {
            thread.quitSafely();
        }
    }

    private TextView createTextView() {
        TextView view = new TextView(appContext);
        view.setTextColor(Color.WHITE);
        view.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        // 等宽字体让 "9%" 与 "100%" 的宽度差异不至于让悬浮窗频繁抖动
        view.setTypeface(Typeface.MONOSPACE);
        view.setGravity(Gravity.CENTER);
        view.setSingleLine(true);
        int padH = dp(8);
        int padV = dp(2);
        view.setPadding(padH, padV, padH, padV);
        GradientDrawable background = new GradientDrawable();
        background.setColor(0x99000000);
        background.setCornerRadius(dp(6));
        view.setBackground(background);
        view.setText("[--%,--°C]");
        return view;
    }

    private WindowManager.LayoutParams createLayoutParams() {
        int type = Build.VERSION.SDK_INT >= Build.VERSION_CODES.O
                ? WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY
                : WindowManager.LayoutParams.TYPE_PHONE;
        int flags = WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
                | WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE
                | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
                | WindowManager.LayoutParams.FLAG_HARDWARE_ACCELERATED;
        WindowManager.LayoutParams params = new WindowManager.LayoutParams(
                WindowManager.LayoutParams.WRAP_CONTENT,
                WindowManager.LayoutParams.WRAP_CONTENT,
                type,
                flags,
                PixelFormat.TRANSLUCENT);
        params.gravity = Gravity.TOP | Gravity.CENTER_HORIZONTAL;
        // 贴在状态栏下方，避免被状态栏遮挡（拿不到状态栏高度时退回 0）
        params.y = statusBarHeight();
        return params;
    }

    private int statusBarHeight() {
        int id = appContext.getResources().getIdentifier("status_bar_height", "dimen", "android");
        if (id <= 0) {
            return 0;
        }
        try {
            return appContext.getResources().getDimensionPixelSize(id);
        } catch (Throwable ignored) {
            return 0;
        }
    }

    private void updateText(int cpuPercent, double temperature) {
        if (textView == null) {
            return;
        }
        String cpuText = cpuPercent >= 0 ? cpuPercent + "%" : "--%";
        String tempText = temperature >= 0 ? Math.round(temperature) + "°C" : "--°C";
        String text = "[" + cpuText + "," + tempText + "]";
        CharSequence current = textView.getText();
        if (current != null && text.contentEquals(current)) {
            return;
        }
        textView.setText(text);
        // 布局参数是 WRAP_CONTENT，文字变长/变短后需要 relayout，否则窗口尺寸停留在首次测量值
        if (attached && windowManager != null && layoutParams != null) {
            try {
                windowManager.updateViewLayout(textView, layoutParams);
            } catch (Throwable ignored) {
            }
        }
    }

    /**
     * 综合 CPU 占用（0~100）。第一次调用没有历史样本，返回 -1 表示暂无数据。
     *
     * <p>Android 10 之后 SELinux 不再允许普通应用读取 /proc/stat（untrusted_app 对
     * proc_stat 连 getattr 都被拒），因此主路径改为读每个核心的 cpuidle 累计空闲时间：
     * 单核 busy = 1 - idle增量 / 实际经过时间。
     *
     * <p>注意两点：sysfs 每读一个文件要几十毫秒，所以时间戳必须紧贴文件读取，
     * 不能用整轮采样前后的统一时间戳（否则 1 秒窗口会被采样耗时本身污染，
     * 空闲时会算出负的占用率）；elapsed 也必须逐核心各自记录。
     */
    private int sampleCpuUsage() {
        int percent = sampleCpuUsageByCpuidle();
        if (percent < 0) {
            percent = sampleCpuUsageByProcStat();
        }
        if (percent < 0) {
            return -1;
        }
        if (lastCpuPercent >= 0) {
            percent = (int) Math.round(lastCpuPercent * 0.4 + percent * 0.6);
        }
        lastCpuPercent = percent;
        return Math.max(0, Math.min(100, percent));
    }

    private int sampleCpuUsageByCpuidle() {
        // 内部按 CPU_IDLE_RESCAN_MS 节流，顺带跟踪核心 hotplug 变化
        if (!rescanCpuIdlePaths()) {
            return -1;
        }
        int cores = cpuIdlePaths.size();
        if (lastCoreIdleUs.length != cores) {
            lastCoreIdleUs = new long[cores];
            lastCoreStampUs = new long[cores];
            Arrays.fill(lastCoreIdleUs, -1L);
            Arrays.fill(lastCoreStampUs, -1L);
            return -1;
        }
        long busySum = 0L;
        long elapsedSum = 0L;
        for (int i = 0; i < cores; i++) {
            String[] paths = cpuIdlePaths.get(i);
            long startUs = SystemClock.elapsedRealtimeNanos() / 1000L;
            long idleUs = 0L;
            boolean ok = true;
            for (String path : paths) {
                long value = readLongValue(path);
                if (value < 0) {
                    ok = false;
                    break;
                }
                idleUs += value;
            }
            long endUs = SystemClock.elapsedRealtimeNanos() / 1000L;
            if (!ok) {
                // 该核心这一轮读失败（常见于核心被 hotplug 下线），
                // 只作废它自己的历史，下一轮重新开始跟踪，不影响其它核心。
                lastCoreIdleUs[i] = -1L;
                lastCoreStampUs[i] = -1L;
                continue;
            }
            long stampUs = (startUs + endUs) / 2L;
            long previousIdle = lastCoreIdleUs[i];
            long previousStamp = lastCoreStampUs[i];
            lastCoreIdleUs[i] = idleUs;
            lastCoreStampUs[i] = stampUs;
            if (previousIdle < 0 || previousStamp < 0) {
                continue;
            }
            long elapsed = stampUs - previousStamp;
            long idleDelta = idleUs - previousIdle;
            if (elapsed <= 0L || idleDelta < 0L) {
                continue;
            }
            long busy = elapsed - idleDelta;
            if (busy < 0L) {
                busy = 0L;
            } else if (busy > elapsed) {
                busy = elapsed;
            }
            busySum += busy;
            elapsedSum += elapsed;
        }
        if (elapsedSum <= 0L) {
            return -1;
        }
        return (int) Math.round(busySum * 100.0 / elapsedSum);
    }

    /**
     * 枚举 /sys/devices/system/cpu/cpuN/cpuidle/stateM/time，按核心分组。
     * 每核的 idle 状态数量可能不同，所以外层列表的下标是核心序号，
     * 内层是该核心全部 state 的 time 文件路径。
     */
    private boolean rescanCpuIdlePaths() {
        long now = SystemClock.elapsedRealtime();
        // 每 CPU_IDLE_RESCAN_MS 无条件重扫一次，这样核心 hotplug 上下线后能自动跟上
        if (now - lastCpuIdleScanMs < CPU_IDLE_RESCAN_MS && !cpuIdlePaths.isEmpty()) {
            return true;
        }
        lastCpuIdleScanMs = now;
        List<String[]> found = new ArrayList<>();
        File cpuRoot = new File("/sys/devices/system/cpu");
        File[] cpuDirs = cpuRoot.listFiles();
        if (cpuDirs == null) {
            return false;
        }
        Arrays.sort(cpuDirs, (left, right) -> naturalCompare(left.getName(), right.getName()));
        for (File cpuDir : cpuDirs) {
            String name = cpuDir.getName();
            if (!name.startsWith("cpu") || name.length() <= 3) {
                continue;
            }
            char first = name.charAt(3);
            if (first < '0' || first > '9') {
                continue;
            }
            File[] states = new File(cpuDir, "cpuidle").listFiles();
            if (states == null || states.length == 0) {
                continue;
            }
            Arrays.sort(states, (left, right) -> naturalCompare(left.getName(), right.getName()));
            List<String> timePaths = new ArrayList<>();
            for (File state : states) {
                if (!state.getName().startsWith("state")) {
                    continue;
                }
                File time = new File(state, "time");
                if (time.canRead()) {
                    timePaths.add(time.getAbsolutePath());
                }
            }
            if (!timePaths.isEmpty()) {
                found.add(timePaths.toArray(new String[0]));
            }
        }
        cpuIdlePaths = found;
        return !found.isEmpty();
    }

    /** 按数字比较 "cpu7" 与 "cpu10"，避免字典序把 cpu10 排到 cpu2 前面。 */
    private static int naturalCompare(String left, String right) {
        int leftIndex = 0;
        int rightIndex = 0;
        while (leftIndex < left.length() && rightIndex < right.length()) {
            char leftChar = left.charAt(leftIndex);
            char rightChar = right.charAt(rightIndex);
            if (Character.isDigit(leftChar) && Character.isDigit(rightChar)) {
                int leftEnd = leftIndex;
                while (leftEnd < left.length() && Character.isDigit(left.charAt(leftEnd))) {
                    leftEnd++;
                }
                int rightEnd = rightIndex;
                while (rightEnd < right.length() && Character.isDigit(right.charAt(rightEnd))) {
                    rightEnd++;
                }
                String leftNumber = left.substring(leftIndex, leftEnd).replaceFirst("^0+(?!$)", "");
                String rightNumber = right.substring(rightIndex, rightEnd).replaceFirst("^0+(?!$)", "");
                if (leftNumber.length() != rightNumber.length()) {
                    return leftNumber.length() - rightNumber.length();
                }
                int compared = leftNumber.compareTo(rightNumber);
                if (compared != 0) {
                    return compared;
                }
                leftIndex = leftEnd;
                rightIndex = rightEnd;
                continue;
            }
            if (leftChar != rightChar) {
                return leftChar - rightChar;
            }
            leftIndex++;
            rightIndex++;
        }
        return (left.length() - leftIndex) - (right.length() - rightIndex);
    }

    /** 读一个只含数字的文件，失败返回 -1。 */
    private static long readLongValue(String path) {
        String value = readFileLine(path);
        if (value == null) {
            return -1L;
        }
        try {
            return Long.parseLong(value.trim());
        } catch (NumberFormatException error) {
            return -1L;
        }
    }

    private int sampleCpuUsageByProcStat() {
        long total = 0L;
        long idle = 0L;
        try (BufferedReader reader = new BufferedReader(
                new InputStreamReader(new FileInputStream("/proc/stat")), 128)) {
            String line = reader.readLine();
            if (line == null || !line.startsWith("cpu")) {
                return -1;
            }
            String[] parts = line.trim().split("\\s+");
            // parts[0] = "cpu"，之后依次是 user nice system idle iowait irq softirq steal
            int limit = Math.min(parts.length, 9);
            for (int i = 1; i < limit; i++) {
                long value;
                try {
                    value = Long.parseLong(parts[i]);
                } catch (NumberFormatException ignored) {
                    continue;
                }
                total += value;
                if (i == 4 || i == 5) {
                    idle += value;
                }
            }
        } catch (Throwable error) {
            return -1;
        }

        long previousTotal = lastTotalTicks;
        long previousIdle = lastIdleTicks;
        lastTotalTicks = total;
        lastIdleTicks = idle;
        if (previousTotal < 0 || previousIdle < 0) {
            return -1;
        }
        long totalDelta = total - previousTotal;
        long idleDelta = idle - previousIdle;
        if (totalDelta <= 0) {
            return -1;
        }
        long busyDelta = totalDelta - idleDelta;
        if (busyDelta < 0) {
            busyDelta = 0;
        }
        int percent = (int) Math.round(busyDelta * 100.0 / totalDelta);
        return Math.max(0, Math.min(100, percent));
    }

    /**
     * 读取 CPU 温度（摄氏度）。优先用 thermal_zone 中像 CPU 的热区，取最大值；
     * 读不到时退回电池温度；都拿不到返回 -1。
     */
    private double sampleTemperature() {
        long now = SystemClock.uptimeMillis();
        if (thermalPaths.isEmpty() && now - lastThermalScanUptime >= THERMAL_RESCAN_MS) {
            rescanThermalZones();
            lastThermalScanUptime = now;
        }
        double best = -1;
        for (String path : thermalPaths) {
            double value = readThermalValue(path);
            if (value > best) {
                best = value;
            }
        }
        if (best >= 0) {
            return best;
        }
        return readBatteryTemperature();
    }

    private void rescanThermalZones() {
        List<String> preferred = new ArrayList<>();
        List<String> fallback = new ArrayList<>();
        File root = new File(THERMAL_ROOT);
        File[] zones = root.listFiles((dir, name) -> name.startsWith("thermal_zone"));
        if (zones != null) {
            for (File zone : zones) {
                File tempFile = new File(zone, "temp");
                if (!tempFile.isFile() || !tempFile.canRead()) {
                    continue;
                }
                String type = readTextFile(new File(zone, "type")).toLowerCase(Locale.US);
                String path = tempFile.getAbsolutePath();
                if (isCpuThermalZone(type)) {
                    preferred.add(path);
                } else if (!isObviouslyNotCpu(type)) {
                    fallback.add(path);
                }
            }
        }
        thermalPaths = preferred.isEmpty() ? fallback : preferred;
        if (thermalPaths.isEmpty()) {
            Log.w(TAG, "no readable thermal zone");
        }
    }

    private static boolean isCpuThermalZone(String type) {
        if (type.isEmpty()) {
            return false;
        }
        for (String hint : CPU_THERMAL_HINTS) {
            if (type.contains(hint)) {
                return true;
            }
        }
        return false;
    }

    private static boolean isObviouslyNotCpu(String type) {
        for (String hint : NON_CPU_THERMAL_HINTS) {
            if (type.contains(hint)) {
                return true;
            }
        }
        return false;
    }

    /** thermal_zone 的 temp 一般是毫摄氏度；个别平台直接给摄氏度。 */
    private static double readThermalValue(String path) {
        String raw = readTextFile(new File(path)).trim();
        if (raw.isEmpty()) {
            return -1;
        }
        try {
            double value = Double.parseDouble(raw);
            if (value > 1000) {
                value /= 1000.0;
            }
            // 合理范围外的值当无效，避免个别热区返回负值/离谱值污染最大值
            if (value < 1 || value > 150) {
                return -1;
            }
            return value;
        } catch (NumberFormatException ignored) {
            return -1;
        }
    }

    private double readBatteryTemperature() {
        try {
            Intent intent = appContext.registerReceiver(null,
                    new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
            if (intent == null) {
                return -1;
            }
            int tenths = intent.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, Integer.MIN_VALUE);
            if (tenths == Integer.MIN_VALUE) {
                return -1;
            }
            return tenths / 10.0;
        } catch (Throwable error) {
            return -1;
        }
    }

    /**
     * 轻量读取一个小文件的单行内容（sysfs 都是短文本），失败返回 null。
     * 不用 BufferedReader 以便把每次读取的开销压到最低——采样窗口对读取耗时很敏感。
     */
    private static String readFileLine(String path) {
        FileInputStream stream = null;
        try {
            stream = new FileInputStream(path);
            byte[] buffer = new byte[64];
            int length = stream.read(buffer);
            if (length <= 0) {
                return null;
            }
            return new String(buffer, 0, length).trim();
        } catch (Throwable ignored) {
            return null;
        } finally {
            if (stream != null) {
                try {
                    stream.close();
                } catch (Throwable ignored) {
                }
            }
        }
    }

    private static String readTextFile(File file) {
        try (BufferedReader reader = new BufferedReader(
                new InputStreamReader(new FileInputStream(file)), 64)) {
            String line = reader.readLine();
            return line == null ? "" : line;
        } catch (Throwable ignored) {
            return "";
        }
    }

    private int dp(int value) {
        return Math.round(value * appContext.getResources().getDisplayMetrics().density);
    }
}
