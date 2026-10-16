package com.example.plugin;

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
        // Log.i(TAG, "Plugin event: " + event);
        if (event == PluginEvent.ON_PREPARE_PROXY) {
            ClassNameCompat.register((Class<?>) args[0], (Class<?>) args[1]);
        }
    }

    private static native String nativeHello();
}