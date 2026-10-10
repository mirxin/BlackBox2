//
// Crreated by Micro
//
package xin.micro.blackbox.client;

import android.util.Log;

import androidx.annotation.Keep;

public class VMCore {
    public static final String TAG = "VMCoreJava";

    private static volatile boolean loaded = false;

    /** 手动加载，由调用方在合适的时机调用一次 */
    public static synchronized void load() {
        if (loaded) return;
        try {
            System.loadLibrary("vmcore");
            loaded = true;
            init();

            Log.i(TAG, "vmcore library loaded successfully");
        } catch (UnsatisfiedLinkError e) {
            Log.e(TAG, "Failed to load vmcore library", e);
            throw e;
        }
    }

    //private
    public static native void init(); // early

    /** 安装 vApp so 加载监听；每个 so 加载成功后扫描其中的 mprotect syscall。 */
    public static native int testMprotectHook();

    public static native void initIORedirect();

    /**
     * 触发宿主进程的 preload 初始化（隐藏模块等）。
     * 与访客 vmpreload.so 的构造函数共用同一套模块回调，幂等。
     */
    public static native void initPreload();

    public static native void setUserId(int userId);
    public static native void setInternalDirectoryPrefix(String prefix);
    public static native void setExternalDirectoryPrefix(String prefix);

    @Keep
    public static String getRedirectPath(String path) {
        return path;
    }

}