package xin.micro.blackbox.client;

import android.util.Log;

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

        VMCore.load();// 只加载 native 库；link 注册在 native_setVpid(vpid) 时才真正开始
        VMCore.native_fakeBuild();
        // 插件不再在这里加载：加载点已下移到 ProcessCore.init()，
        // 按当前进程类型（Main / Server / BAppClient）选择对应的入口。

        Log.i(TAG, "ClientMain init completed");
    }
}
