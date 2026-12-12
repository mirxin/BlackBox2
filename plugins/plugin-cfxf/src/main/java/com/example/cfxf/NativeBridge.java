package com.example.cfxf;

import android.util.Log;

import java.io.File;

/**
 * 加载插件自带的 native 库（libcfxf.so）。
 *
 * <p>库随插件 zip 下发，解包后位于 {@code <pluginDir>/lib/arm64-v8a/libcfxf.so}，
 * 只能 {@code System.load(绝对路径)}，{@code loadLibrary} 找不到宿主的 native 目录。</p>
 */
final class NativeBridge {
    private static final String TAG = "CfxfPlugin";
    private static boolean loaded;

    private NativeBridge() {
    }

    static synchronized boolean load(File pluginDir) {
        if (loaded) {
            return true;
        }
        try {
            System.load(new File(pluginDir, "lib/arm64-v8a/libcfxf.so").getAbsolutePath());
            loaded = true;
            Log.i(TAG, "native loaded: " + native_version());
            return true;
        } catch (Throwable error) {
            Log.e(TAG, "unable to load libcfxf.so", error);
            return false;
        }
    }

    /** 抓一次碰撞体快照并返回已排版好的文本；失败时文本里写明原因。 */
    static native String native_capture(int maxBodies);

    static native String native_version();
}
