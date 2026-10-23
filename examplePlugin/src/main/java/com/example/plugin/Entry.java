package com.example.plugin;

import android.app.Application;
import android.util.Log;

import java.io.File;

import xin.micro.blackbox.client.plugins.BlackBoxPlugin;
import xin.micro.blackbox.client.plugins.PluginEvent;

public final class Entry implements BlackBoxPlugin {
    private static final String TAG = "ExamplePlugin";

    @Override
    public boolean onLoad(File pluginDir) {
        try {
            File nativeLibrary = new File(pluginDir, "lib/arm64-v8a/libexample.so");
            System.load(nativeLibrary.getAbsolutePath());
            Log.i(TAG, "Hello World from plugin: " + nativeHello());

            ClassNameCompat.install();
            // ObjectCompat.install();
            return true;
        } catch (Throwable error) {
            Log.e(TAG, "Unable to load example native library", error);
            return false;
        }
    }

    @Override
    public void onEvent(PluginEvent event, Object... args) {
        if (event == PluginEvent.ON_PREPARE_PROXY) {
            ClassNameCompat.register((Class<?>) args[0], (Class<?>) args[1]);
        }
        if (event == PluginEvent.AFTER_APPLICATION_CREATE) {
            // args[2] 是 guest 的 Application。插件加载器看不到访客 APK 的类，
            // 必须借它的 ClassLoader 去解析 com.tencent.mobileqq.*。
            Application application = args.length > 2 && args[2] instanceof Application
                    ? (Application) args[2]
                    : null;
            // TencentCompat 除了用 application.getClassLoader() 直接查类名，还会在类名被
            // 混淆时通过 DexKit（box-native）解析访客 APK 兜底定位，所以这里把整个
            // Application 传下去。
            if (args[0] == "com.tencent.mobileqq") {
                TencentCompat.install(application);
                QQCompat1.install(application);
                QQCompat2.install(application);
                QQCompat3.install(application);
                QQCompat4.install(application);
                QQCompat5.install(application);
                QQCompat6.install(application);
                QQCompat7.install(application);
            }
        }
    }

    private static native String nativeHello();
}