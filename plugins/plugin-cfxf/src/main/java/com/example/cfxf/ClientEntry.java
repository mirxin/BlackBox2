package com.example.cfxf;

import android.app.Application;
import android.util.Log;

import xin.micro.blackbox.share.plugins.BlackBoxPlugin;
import xin.micro.blackbox.share.plugins.PluginApi;
import xin.micro.blackbox.share.plugins.PluginEvent;

/**
 * 虚拟应用进程入口：只在超凡先锋（{@code com.netease.cfxf.m4399}）的进程里挂悬浮窗。
 *
 * <p>浮窗数据全部来自 native 侧读本进程内存（碰撞体快照），Java 只负责显示。</p>
 */
public final class ClientEntry implements BlackBoxPlugin {
    private static final String TAG = "CfxfPlugin";
    private static final String TARGET_PACKAGE = "com.netease.cfxf.m4399";

    private CfxfOverlay overlay;

    @Override
    public boolean onLoad(PluginApi api) {
        Log.i(TAG, "onLoad id=" + api.getPluginId() + " process=" + api.getProcessType());
        // 即使 native 加载失败也保持插件加载：悬浮窗照样能起来，
        // 只是文本里会显示 UnsatisfiedLinkError，便于现场排查。
        if (!NativeBridge.load(api.getPluginDir())) {
            Log.w(TAG, "libcfxf.so 未加载，悬浮窗会显示加载失败原因");
        }
        return true;
    }

    @Override
    public void onEvent(PluginEvent event, Object... args) {
        if (event != PluginEvent.AFTER_APPLICATION_CREATE) {
            return;
        }
        final String packageName = args.length > 0 && args[0] instanceof String
                ? (String) args[0] : "";
        if (!TARGET_PACKAGE.equals(packageName)) {
            return;
        }
        Application application = args.length > 2 && args[2] instanceof Application
                ? (Application) args[2] : null;
        if (application == null || overlay != null) {
            return;
        }
        overlay = CfxfOverlay.install(application);
        Log.i(TAG, "overlay installed for " + packageName);
    }
}
