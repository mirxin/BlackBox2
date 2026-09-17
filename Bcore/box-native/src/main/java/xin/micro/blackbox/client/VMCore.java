//
// Crreated by Micro
//
package xin.micro.blackbox.client;
import androidx.annotation.Keep;
import android.util.Log;

public class VMCore {
    public static final String TAG = "VMCoreJava";
    static {
        try {
            System.loadLibrary("vmcore");
            Log.i(TAG, "vmcore library loaded successfully");
        } catch (UnsatisfiedLinkError e) {
            Log.e(TAG, "Failed to load vmcore library", e);
            throw e;
        }
    }
    public static native void init();


    //for jni
    @Keep
    public static String getRedirectPath(String path) {
        //将传入"/sdcard" "/data" 需要返回加上EnvPath的path
        // BEnvironmentX.
        //复杂动态重定向规则
        return path;
    }
}