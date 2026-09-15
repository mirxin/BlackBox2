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
    public static String redirectPath(String path) {
        Log.i(TAG,"redpath from JNI "+path);
        //复杂动态重定向规则
        return path;
    }
}