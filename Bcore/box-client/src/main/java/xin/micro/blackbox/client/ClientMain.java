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

        // 映射隐藏（map hider / memory hider）已迁移到 native 的 hide 模块，
        // 由 preload 框架统一初始化：宿主通过 VMCore 入口，访客通过 vmpreload.so。
        VMCore.load();//自动调用initPreload
        // 伪装设备信息：native 侧 hook 系统属性（ro.product.*），JNI 侧覆写
        // android.os.Build 的静态字段，供 guest 业务代码读取。
        VMCore.fakeBuild();
        Loader.hookLog();
        // 让 BlackBox 生成的动态代理在 getClass().getName() 上伪装成系统原本的
        // Stub$Proxy（ActivityManager.getService()/NotificationManager 等入口的兜底，
        // PM 已在 LitePackageManagerStub 里换成真实 Stub$Proxy，不依赖此处）。
        // ClassNameCompat.install();
        PluginManager.loadPlugins(BEnvironmentX.PrivateRoot.Cache.getDir());

        Log.i(TAG, "ClientMain init completed");
    }
}
