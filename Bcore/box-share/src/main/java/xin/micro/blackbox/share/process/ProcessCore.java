package xin.micro.blackbox.share.process;

import android.content.Context;
import android.content.Intent;
import android.os.IBinder;
import android.os.Bundle;
import android.os.Process;
import android.app.ActivityManager;

import xin.micro.blackbox.share.R;
import xin.micro.blackbox.utils.compat.BuildCompat;
import xin.micro.blackbox.share.model.ProcessType;
import xin.micro.blackbox.utils.Slog;

//Micro
//底层文件 不应依赖其他文件
public class ProcessCore {
    public static ProcessCore instance = new ProcessCore();
    private ProcessType type;
    private Context selfContext;
    private Thread.UncaughtExceptionHandler mExceptionHandler;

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
        Slog.i("CoreApp", "Process "+Process.myPid()+" T:"+this.type);
    }

    public static ProcessCore getInstance() {
        return instance;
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
        return mExceptionHandler;
    }

    public void setExceptionHandler(Thread.UncaughtExceptionHandler exceptionHandler) {
        mExceptionHandler = exceptionHandler;
    }
}
