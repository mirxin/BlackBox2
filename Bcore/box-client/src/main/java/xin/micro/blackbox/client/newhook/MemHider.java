package xin.micro.blackbox.client.newhook;

import android.util.Log;

/**
 * Memory Hider - 隐藏敏感内存区域，绕过反作弊检测
 * 
 * 该模块通过Hook系统调用，在读取/proc/self/maps时动态过滤掉：
 * 1. libart.so中被PineCore修改的可执行内存区域
 * 2. PineCore分配的匿名可执行内存 ([anon:pine codes?])
 * 
 * 使用方法：
 * MemHider.initialize();
 * MemHider.addHiddenPattern("libart.so");
 * MemHider.addHiddenPattern("pine");
 * MemHider.startHiding();
 */
public class MemHider {
    private static final String TAG = "MemHider";
    private static boolean sInitialized = false;
    
    static {
        try {
            System.loadLibrary("MemHider");
            Log.i(TAG, "MemHider native library loaded");
        } catch (UnsatisfiedLinkError e) {
            Log.e(TAG, "Failed to load MemHider native library", e);
        }
    }
    
    /**
     * 初始化内存隐藏模块
     * 会自动添加默认的隐藏模式：libart.so, pine, [anon:pine, codes?
     */
    public static void initialize() {
        if (!sInitialized) {
            nativeInitialize();
            sInitialized = true;
            Log.i(TAG, "MemHider initialized");
        }
    }
    
    /**
     * 开始隐藏内存区域
     * 必须在initialize之后调用
     */
    public static void startHiding() {
        if (!sInitialized) {
            initialize();
        }
        nativeStartHiding();
        Log.i(TAG, "Memory hiding started");
    }
    
    /**
     * 停止隐藏内存区域
     */
    public static void stopHiding() {
        nativeStopHiding();
        Log.i(TAG, "Memory hiding stopped");
    }
    
    /**
     * 添加需要隐藏的内存区域名称模式
     * @param pattern 字符串模式（例如 "libart.so", "pine", "[anon:pine"）
     */
    public static void addHiddenPattern(String pattern) {
        if (pattern == null || pattern.isEmpty()) return;
        nativeAddHiddenPattern(pattern);
        Log.d(TAG, "Added hidden pattern: " + pattern);
    }
    
    /**
     * 添加需要隐藏的内存地址范围
     * @param start 起始地址
     * @param end 结束地址
     * @param description 描述
     */
    public static void addHiddenRange(long start, long end, String description) {
        if (start >= end) return;
        nativeAddHiddenRange(start, end, description);
        Log.d(TAG, "Added hidden range: 0x" + Long.toHexString(start) + 
              "-0x" + Long.toHexString(end) + " (" + description + ")");
    }
    
    /**
     * 检查是否已初始化
     */
    public static boolean isInitialized() {
        return sInitialized;
    }
    
    // Native methods
    private static native void nativeInitialize();
    private static native void nativeStartHiding();
    private static native void nativeStopHiding();
    private static native void nativeAddHiddenPattern(String pattern);
    private static native void nativeAddHiddenRange(long start, long end, String description);
}