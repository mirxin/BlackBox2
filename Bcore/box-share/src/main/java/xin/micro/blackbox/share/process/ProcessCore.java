package xin.micro.blackbox.share.process;

import android.app.ActivityManager;
import android.content.Context;
import android.os.Process;

import xin.micro.blackbox.share.R;
import xin.micro.blackbox.share.model.ProcessType;
import xin.micro.blackbox.share.plugins.PluginEvent;
import xin.micro.blackbox.share.plugins.PluginManager;
import xin.micro.blackbox.utils.Slog;

//Micro
//底层文件 不应依赖其他文件
public class ProcessCore {
    public static final ProcessCore INSTANCE = new ProcessCore();
    private ProcessType type;
    private Context selfContext;
    private Thread.UncaughtExceptionHandler exceptionHandler;

    private ProcessCore() {

    }

    public void init(Context context) {
        this.selfContext = context;
        String processName = getProcessName(this.selfContext);

        if (processName.equals(this.getHostPackageName())) {
            type = ProcessType.Main;//主线程
        } else if (processName.endsWith(this.selfContext.getString(R.string.black_box_service_name))) {
            type = ProcessType.Server;//服务进程
        } else {
            type = ProcessType.BAppClient;//虚拟APP
        }
        Slog.i("[CoreApp]", "Process "+Process.myPid()+" T:"+this.type);

        // 插件加载点：按本进程的 ProcessType 只加载对应入口（见 PluginManager）。
        // 必须放在这里而不是各进程的初始化代码里 —— 主进程 / 服务进程 / 虚拟应用进程
        // 三种流程的共同点只有 ProcessCore.init()。loadPlugins 内部用
        // BEnvironmentX.PrivateRoot.Cache，那个路径依赖 selfContext，所以只能在
        // selfContext/type 都就绪之后调用。
        loadPlugins(context);
    }

    private void loadPlugins(Context context) {
        try {
            PluginManager.loadPlugins(context);
            switch (type) {
                case Main:
                    PluginManager.dispatchEvent(PluginEvent.ON_MAIN_PROCESS_INIT, context);
                    break;
                case Server:
                    PluginManager.dispatchEvent(PluginEvent.ON_SERVICE_INIT, context);
                    break;
                case BAppClient:
                default:
                    // 虚拟应用进程的 ON_CLIENT_INIT 由 BClient 在拿到 ClientConfig 后派发
                    break;
            }
        } catch (Throwable e) {
            // 插件是增强能力，任何失败都不能让进程起不来
            Slog.e("[CoreApp]", "Plugin loading failed in " + type + ": " + e);
        }
    }

    public static ProcessCore getInstance() {
        return INSTANCE;
    }

    public Context getContext() {
        return selfContext;
    }

    private static String getProcessName(Context context) {
        int pid = Process.myPid();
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

    public String getHostPackageName() {
        return selfContext.getPackageName();//xin.micro.blackbox ?
    }

    public boolean isVirtualProcess() {
        return type == ProcessType.BAppClient;
    }

    public boolean isMainProcess() {
        return type == ProcessType.Main;
    }

    public boolean isServerProcess() {
        return type == ProcessType.Server;
    }

    public ProcessType getProcessType() {
        return type;
    }

    public Thread.UncaughtExceptionHandler getExceptionHandler() {
        return exceptionHandler;
    }

    public void setExceptionHandler(Thread.UncaughtExceptionHandler exceptionHandler) {
        this.exceptionHandler = exceptionHandler;
    }
}
