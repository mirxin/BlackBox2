package xin.micro.blackbox.client.newhook;

import android.util.Log;
import top.canyie.pine.Pine;
import top.canyie.pine.PineConfig;
import top.canyie.pine.callback.MethodHook;
import xin.micro.blackbox.client.newhook.hooks.app.PendingIntentHook;
import xin.micro.blackbox.client.newhook.hooks.io.UnixFileSystemProviderHook;
import xin.micro.blackbox.client.newhook.hooks.lang.loadLibraryHook;
import xin.micro.blackbox.client.newhook.hooks.pm.PackageManagerHook;

/**
 * PineCore 加载器
 * 负责初始化 Pine 框架并注册所有 hook
 * @author Micro(mail@micro.xin)
 */
public class PineCoreLoader {
    private static final String TAG = "PineCoreLoader";
    private static boolean initialized = false;

    public static void init() {
        if (initialized) {
            return;
        }

        try {
            Log.i(TAG, "Initializing PineCore...");
            long startTime = System.currentTimeMillis();
            
            // 配置 Pine
            PineConfig.debug = false;//更多日志
            PineConfig.debuggable = true;
            
            // 初始化 Pine
            Pine.ensureInitialized();
            
            // 注册所有 hook
            registerHooks();
            
            initialized = true;

            long cost = System.currentTimeMillis() - startTime;
            Log.i(TAG, "PineCoreLoader initialized successfully, cost: " + cost + "ms");
        } catch (Throwable e) {
            Log.e(TAG, "Failed to initialize PineCore", e);
        }
    }

    private static void registerHooks() {
        try {
            // 注册 PendingIntent hook
            PendingIntentHook.register();
            
            // 注册 UnixFileSystemProvider hook (修复 Termux 路径问题)
            UnixFileSystemProviderHook.register();

            // 注册 loadLibrary hook (监控和记录Native库加载)
            loadLibraryHook.register();

            // 注册 PackageManager hook (监控和拦截应用信息查询)
            //PackageManagerHook.register();
            
            Log.i(TAG, "All hooks registered successfully");
        } catch (Throwable e) {
            Log.e(TAG, "Failed to register hooks", e);
        }
    }


    /**
     * 检查是否已初始化
     */
    public static boolean isInitialized() {
        return initialized;
    }
}
