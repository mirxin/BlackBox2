package xin.micro.blackbox.client;

import android.util.Log;

import xin.micro.blackbox.client.newhook.PineCoreLoader;
import xin.micro.blackbox.client.newhook.MemHider;
import xin.micro.blackbox.client.newhook.hooks.lang.loadLibraryHook;
import xin.micro.blackbox.dobby.DobbyManager;

public class ClientMain {
    private static final String TAG = "ClientMain";
    private static ClientMain instance = new ClientMain();

    public static ClientMain getInstance() {
        return instance;
    }

    private ClientMain() {
    }

    public void init() {
        Log.i(TAG, "ClientMain init start");

        try {
            // 初始化 PineCore 框架
            PineCoreLoader.init();
            DobbyManager.initHooks();//测试
            Log.i(TAG, "PineCoreLoader initialized");
        } catch (Throwable e) {
            Log.e(TAG, "Failed to initialize PineCoreLoader", e);
        }
        // MemHider.initialize();
        // MemHider.addHiddenPattern("libart.so");
        // MemHider.addHiddenPattern("pine");
        // MemHider.startHiding();

        Log.i(TAG, "ClientMain init completed");
    }
}
