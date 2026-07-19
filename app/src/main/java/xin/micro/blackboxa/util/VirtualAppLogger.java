package xin.micro.blackboxa.util;

import android.content.Context;
import android.util.Log;

import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

public final class VirtualAppLogger {
    private static final String TAG = "VirtualAppLogger";
    private static final String PREF_NAME_SUFFIX = "_preferences";
    private static final String PREF_SAVE_LOG = "save_log";
    private static final Map<String, LogJob> jobs = new ConcurrentHashMap<>();

    private VirtualAppLogger() {
    }

    public static boolean isEnabled(Context context) {
        Context appCtx = context.getApplicationContext() != null ? context.getApplicationContext() : context;
        return appCtx.getSharedPreferences(appCtx.getPackageName() + PREF_NAME_SUFFIX, Context.MODE_PRIVATE)
                .getBoolean(PREF_SAVE_LOG, false);
    }

    public static void startLogging(Context context, String packageName, String processName) {
        if (!isEnabled(context)) {
            Log.d(TAG, "logging disabled, skip for " + (packageName != null ? packageName : "unknown") + "/" + (processName != null ? processName : "unknown"));
            return;
        }
        String key = (packageName != null ? packageName : "unknown") + "@" + (processName != null ? processName : "unknown");
        if (jobs.containsKey(key)) {
            return;
        }
        Context appCtx = context.getApplicationContext() != null ? context.getApplicationContext() : context;
        LogJob job = new LogJob(appCtx, packageName, processName);
        jobs.put(key, job);
        job.start();
        Log.d(TAG, "startLogging for " + key);
    }

    public static void stopLogging(String packageName, String processName) {
        String key = (packageName != null ? packageName : "unknown") + "@" + (processName != null ? processName : "unknown");
        LogJob job = jobs.remove(key);
        if (job != null) {
            job.stop();
        }
        Log.d(TAG, "stopLogging " + key);
    }

    public static void stopAllLogging() {
        for (LogJob job : jobs.values()) {
            job.stop();
        }
        jobs.clear();
        Log.d(TAG, "stopAllLogging");
    }

    private static class LogJob {
        private final Context context;
        private final String packageName;
        private final String processName;
        private volatile boolean running;
        private Process process;

        LogJob(Context context, String packageName, String processName) {
            this.context = context;
            this.packageName = packageName;
            this.processName = processName;
        }

        void start() {
            running = true;
            Thread thread = new Thread(() -> {
                try {
                    ProcessBuilder pb = new ProcessBuilder("logcat", "-v", "time");
                    pb.redirectErrorStream(true);
                    process = pb.start();
                    BufferedReader reader = new BufferedReader(new InputStreamReader(process.getInputStream()));
                    String line;
                    while (running && (line = reader.readLine()) != null) {
                        if (matches(line)) {
                            try {
                                LogFileHelper.writeLog(context, packageName, android.os.Process.myPid(), line);
                            } catch (Exception e) {
                                Log.e(TAG, "Failed to write log line", e);
                            }
                        }
                    }
                    reader.close();
                } catch (Exception e) {
                    Log.e(TAG, "LogJob encountered error", e);
                } finally {
                    stopProcess();
                }
            }, "VirtualAppLogger-" + packageName);
            thread.setDaemon(true);
            thread.start();
        }

        private boolean matches(String line) {
            if (packageName != null && !packageName.isEmpty() && line.contains(packageName)) {
                return true;
            }
            return processName != null && !processName.isEmpty() && line.contains(processName);
        }

        void stop() {
            running = false;
            stopProcess();
        }

        private void stopProcess() {
            try {
                if (process != null) {
                    process.destroy();
                }
            } catch (Exception e) {
                Log.e(TAG, "Failed to destroy logcat process", e);
            } finally {
                process = null;
            }
        }
    }
}
