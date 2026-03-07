package xin.micro.blackbox.dobby;

import android.util.Log;

/**
 * Dobby Hook框架的Java包装类
 * 用于在Java层加载Dobby库并提供Hook功能
 */
public class DobbyManager {
    private static final String TAG = "DobbyManager";
    
    static {
        try {
            System.loadLibrary("dobby_product");
            Log.i(TAG, "Dobby library loaded successfully");
        } catch (UnsatisfiedLinkError e) {
            Log.e(TAG, "Failed to load Dobby library", e);
        }
    }
    
    /**
     * 初始化Dobby Hook
     * 这是一个Native方法，将在Native层设置Hook
     */
    public static native void initHooks();
    
    /**
     * 安装对libc open函数的Hook
     */
    public static native void hookOpen();
    
    /**
     * 卸载Hook，恢复原始函数
     */
    public static native void unhookOpen();
}