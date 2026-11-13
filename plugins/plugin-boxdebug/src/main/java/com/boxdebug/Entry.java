package com.boxdebug;

import android.app.Application;
import android.util.Log;

import java.io.File;

import xin.micro.blackbox.share.plugins.BlackBoxPlugin;
import xin.micro.blackbox.share.plugins.PluginApi;
import xin.micro.blackbox.share.plugins.PluginEvent;

/**
 * boxdebug 插件入口。
 *
 * <p>模块在访客进程里创建全屏调试浮窗，并监听音量键：音量上键显示，音量下键隐藏。</p>
 */
public final class Entry implements BlackBoxPlugin {
    private static final String TAG = "BoxDebug";

    private File pluginDir;

    @Override
    public boolean onLoad(PluginApi api) {
        this.pluginDir = api.getPluginDir();
        Log.i(TAG, "BoxDebug plugin loaded from " + pluginDir);
        return true;
    }

    @Override
    public void onEvent(PluginEvent event, Object... args) {
        if (event != PluginEvent.AFTER_APPLICATION_CREATE) {
            return;
        }
        // args[2] 是访客的 Application。浮窗和生命周期监听都挂在它上面，
        // 这样插件不需要依赖任何 Activity 类名，也不会被宿主进程干扰。
        Application application = args.length > 2 && args[2] instanceof Application
                ? (Application) args[2] : null;
        if (application == null) {
            Log.w(TAG, "AFTER_APPLICATION_CREATE without Application, skip");
            return;
        }
        DebugSession.install(application, pluginDir);
    }
}
