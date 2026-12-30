/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
package xin.micro.blackbox.share.process;

import android.app.ActivityManager;
import android.content.Context;
import android.os.Process;

import xin.micro.blackbox.share.model.ProcessType;
import xin.micro.blackbox.share.plugins.PluginEvent;
import xin.micro.blackbox.share.plugins.PluginManager;
import xin.micro.blackbox.utils.Slog;

//Micro
//底层文件 不应依赖其他文件
public class ProcessCore {
    private static final ProcessCore INSTANCE = new ProcessCore();
    private ProcessType type;
    private Context context;
    private Thread.UncaughtExceptionHandler exceptionHandler;

    private ProcessCore() {

    }

    public void init(Context context, ProcessType type) {
        this.context = context;
        this.type = type;
    
        Slog.i("[CoreApp]", "Process "+Process.myPid()+" T:"+this.type);

        // 插件加载点：按本进程的 ProcessType 只加载对应入口（见 PluginManager）。
        // 必须放在这里而不是各进程的初始化代码里 —— 主进程 / 服务进程 / 虚拟应用进程
        // 三种流程的共同点只有 ProcessCore.init()。loadPlugins 内部用
        // BEnvironmentX.PrivateRoot.Cache，那个路径依赖 context，所以只能在
        // context/type 都就绪之后调用。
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
        return context;
    }

    public String getHostPackageName() {
        return context.getPackageName();//xin.micro.blackbox ?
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

}
