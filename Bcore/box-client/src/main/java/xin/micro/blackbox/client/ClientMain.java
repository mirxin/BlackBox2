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
        Log.i("[CoreApp]", "EVENT: ClientMain");

        VMCore.load();//自动调用initPreload
        VMCore.fakeBuild();
        PluginManager.loadPlugins(BEnvironmentX.PrivateRoot.Cache.getDir());

        Log.i(TAG, "ClientMain init completed");
    }
}
