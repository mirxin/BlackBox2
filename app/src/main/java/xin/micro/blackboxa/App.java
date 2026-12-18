package xin.micro.blackboxa;

import android.app.Application;
import android.content.Context;
import android.util.Log;

import xin.micro.blackbox.IronCore;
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
            ControlApiStore.recordStartupLine(this, "attachBaseContext ok, process="
                    + ControlApiStore.processName());
        } catch (Exception e) {
            ControlApiStore.recordStartupFailure(this, "App.attachBaseContext", e);
            e.printStackTrace();
        }
    }

    @Override
    public void onCreate() {
        super.onCreate();
        // doCreate() 里会拉起守护服务、预取系统服务、初始化插件，任何一步抛异常都会
        // 让整个进程在 BroadcastReceiver 被调用之前就死掉 —— 那时 ControlApiReceiver
        // 一条日志都来不及打，命令行只能看到 result=0 无 data。所以这里必须兜住并落盘，
        // 否则「广播没送到」和「进程初始化炸了」永远分不清。
        try {
            IronCore.getInstance().doCreate();
            ControlApiStore.recordStartupLine(this, "doCreate ok, process="
                    + ControlApiStore.processName());
        } catch (Throwable error) {
            // 先落盘再原样抛出：崩溃行为与改动前一致（该崩还是崩），但磁盘上留下了
            // 栈，事后能确认「进程初始化炸了」而不是「广播没送到」。
            ControlApiStore.recordStartupFailure(this, "App.onCreate/doCreate", error);
            if (error instanceof RuntimeException) {
                throw (RuntimeException) error;
            }
            if (error instanceof Error) {
                throw (Error) error;
            }
            throw new RuntimeException(error);
        }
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
            if (!IronCore.getInstance().isMainProcess()) {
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
