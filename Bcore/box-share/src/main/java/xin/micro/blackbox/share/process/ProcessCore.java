package xin.micro.blackbox.share.process;

import android.content.Context;
import android.content.Intent;
import android.os.IBinder;
import android.os.Bundle;

import xin.micro.blackbox.utils.compat.BuildCompat;
import xin.micro.blackbox.share.model.ProcessType;

//Micro
//底层文件 不应依赖其他文件
public class ProcessCore {
    public static ProcessCore instance = new ProcessCore();
    private ProcessType type;
    private Context selfContext;
    private Thread.UncaughtExceptionHandler mExceptionHandler;

    private ProcessCore() {

    }

    public void init(ProcessType type, Context context) {
        this.type = type;
        this.selfContext = context;
    }

    public static ProcessCore getInstance() {
        return instance;
    }

    public Context getContext() {
        return selfContext;
    }

    public String getHostPackageName() {
        return selfContext.getPackageName();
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

    public Thread.UncaughtExceptionHandler getExceptionHandler() {
        return mExceptionHandler;
    }

    public void setExceptionHandler(Thread.UncaughtExceptionHandler exceptionHandler) {
        mExceptionHandler = exceptionHandler;
    }
}
