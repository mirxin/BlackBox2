package xin.micro.blackbox.client;

import android.util.Log;

import xin.micro.blackbox.BEnvironmentX;
import xin.micro.blackbox.client.arthook.Loader;
import xin.micro.blackbox.client.plugins.PluginManager;

public class ClientMain {
    private static final String TAG = "ClientMain";
    private static ClientMain instance = new ClientMain();

    private ClientMain() {
    }

    public static ClientMain getInstance() {
        return instance;
    }

    public void init() {
        Log.i("CoreApp", "EVENT: ClientMain");

        VMCore.load();
        Loader.hookLog();
        PluginManager.loadPlugins(BEnvironmentX.PrivateRoot.Cache.getDir());
        // 映射隐藏（map hider / memory hider）已迁移到 native 的 hide 模块，
        // 由 preload 框架统一初始化：宿主通过 VMCore 入口，访客通过 vmpreload.so。
        VMCore.initPreload();
        // int i = VMCore.testMprotectHook();// syscall hook
        Log.i(TAG, "ClientMain init completed");
    }
}
