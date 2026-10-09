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
    public static native int hideModuleMemory(String moduleAbsolutePath);

    /** 安装 /proc/self/maps 的 read 过滤；返回实际安装的 hook 数量。 */
    public static native int installMapHider();

    public static native void setUserId(int userId);
    public static native void setInternalDirectoryPrefix(String prefix);
    public static native void setExternalDirectoryPrefix(String prefix);

    @Keep
    public static String getRedirectPath(String path) {
        return path;
    }

}