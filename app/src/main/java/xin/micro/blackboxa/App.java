package xin.micro.blackboxa;

import android.app.Application;
import android.content.Context;
import android.util.Log;

import xin.micro.blackbox.BlackBoxCore;
import xin.micro.blackboxa.util.PerfMonitor;
import xin.micro.blackboxa.view.main.BlackBoxLoadCallback;

public class App extends Application {
    public static final String TAG = "BApplication";
    private static Context context;

    public static Context getInstance() {
        return context;
    }

    @Override
    public void attachBaseContext(Context base) {
        super.attachBaseContext(base);
        context = base;
        int pid = android.os.Process.myPid();
        Log.d("[CoreApp]", "attachBaseContext 当前进程PID: " + pid);

        try {
            BlackBoxLoadCallback callback = new BlackBoxLoadCallback();
            callback.attachBaseContext(context);
            callback.addLifecycleCallback();
        } catch (Exception e) {
            e.printStackTrace();
        }
    }

    @Override
    public void onCreate() {
        super.onCreate();
        BlackBoxCore.get().doCreate();
        restorePerfMonitor();
    }

    /**
     * 恢复上次退出时的性能监测开关。
     * 只在权限仍然存在时启动；权限被系统收回时把开关一并改回关闭，避免设置页显示与实际不符。
     */
    private void restorePerfMonitor() {
        try {
            // 只有主进程需要这个悬浮窗：:p0 / :black 等子进程也会跑 Application.onCreate，
            // 若不加判定会重复添加窗口（同 uid 下多个 overlay 叠在同一位置）。
            if (!BlackBoxCore.get().isMainProcess()) {
                return;
            }
            boolean enabled = context.getSharedPreferences(context.getPackageName() + "_preferences",
                    Context.MODE_PRIVATE).getBoolean(PerfMonitor.PREF_KEY, false);
            if (!enabled) {
                return;
            }
            if (PerfMonitor.canDrawOverlays(context)) {
                PerfMonitor.start(context);
            } else {
                context.getSharedPreferences(context.getPackageName() + "_preferences",
                                Context.MODE_PRIVATE)
                        .edit()
                        .putBoolean(PerfMonitor.PREF_KEY, false)
                        .apply();
            }
        } catch (Throwable error) {
            Log.w(TAG, "restore perf monitor failed", error);
        }
    }
}
