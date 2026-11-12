package com.example.plugin;

import android.app.Application;
import android.util.Log;

import java.io.File;

import xin.micro.blackbox.client.plugins.BlackBoxPlugin;
import xin.micro.blackbox.client.plugins.PluginEvent;

/**
 * 插件模板入口。
 *
 * <p>这是「最小可用插件」的样板：加载自带的 native 库打一行日志，然后把宿主抛过来的
 * 事件原样打印出来。复制这个目录（连同 build.gradle / boxplugin.json / CMakeLists.txt）
 * 就是新插件的起点。
 *
 * <p>注意三件事：
 * <ul>
 *   <li>插件没有 unload：{@link #onLoad} 失败会被宿主直接丢弃，成功之后无法卸载。</li>
 *   <li>{@link #onEvent} 永远在宿主主线程之外的加载流程里被调用，不要在里面做重活。</li>
 *   <li>宿主按 boxplugin.json 的 mainClass 字符串反射加载本类，所以插件不能跑 R8 混淆。</li>
 * </ul>
 */
public final class Entry implements BlackBoxPlugin {
    private static final String TAG = "ExamplePlugin";

    @Override
    public boolean onLoad(File pluginDir) {
        try {
            // native 库随 zip 下发，解包后位于 <pluginDir>/lib/arm64-v8a/。
            File nativeLibrary = new File(pluginDir, "lib/arm64-v8a/libexample.so");
            System.load(nativeLibrary.getAbsolutePath());
            Log.i(TAG, "Hello World from plugin: " + native_hello());
            return true;
        } catch (Throwable error) {
            // 返回 false 后宿主会记录失败并跳过本插件，不会重试。
            Log.e(TAG, "Unable to load example native library", error);
            return false;
        }
    }

    @Override
    public void onEvent(PluginEvent event, Object... args) {
        switch (event) {
            case ON_CLIENT_INIT:
                // args[0] = ClientConfig
                Log.i(TAG, "ON_CLIENT_INIT args=" + args.length);
                break;
            case ON_CLIENT_BIND_APPLICATION:
                // args[0] = packageName, args[1] = processName
                Log.i(TAG, "ON_CLIENT_BIND_APPLICATION " + args[0] + " / " + args[1]);
                break;
            case AFTER_APPLICATION_CREATE:
                // args[0] = packageName, args[1] = processName, args[2] = guest Application
                Application guest = args.length > 2 && args[2] instanceof Application
                        ? (Application) args[2]
                        : null;
                Log.i(TAG, "AFTER_APPLICATION_CREATE " + args[0]
                        + " app=" + (guest == null ? "null" : guest.getClass().getName()));
                break;
            case ON_PREPARE_PROXY:
                // args[0] = 代理 Class, args[1] = 真实 Class
                Log.i(TAG, "ON_PREPARE_PROXY " + args[0] + " -> " + args[1]);
                break;
            default:
                break;
        }
    }

    private static native String native_hello();
}
