package xin.micro.blackbox.client;

import android.util.Log;

import xin.micro.blackbox.dobby.DobbyManager;
import xin.micro.blackbox.client.VMCore;
import xin.micro.blackbox.client.arthook.Loader;

public class ClientMain {
    private static final String TAG = "ClientMain";
    private static ClientMain instance = new ClientMain();
    private ClientMain() {}

    public static ClientMain getInstance() {
        return instance;
    }


    public void init() {
        Log.i("CoreApp", "EVENT: ClientMain");

        VMCore.load();
        Loader.hookLog();
        Log.i(TAG, "ClientMain init completed");
    }
}
