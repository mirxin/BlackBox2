package xin.micro.blackbox.client;

import android.util.Log;

public class VMCore {
    public static final String TAG = "VMCoreJava";

    private static volatile boolean loaded = false;

    public static synchronized void load() {
        if (loaded) {
            return;
        }
        try {
            System.loadLibrary("vmcore");
            native_initPreload();
            loaded = true;
            Log.i(TAG, "vmcore library loaded successfully");
        } catch (UnsatisfiedLinkError e) {
            Log.e(TAG, "Failed to load vmcore library", e);
            throw e;
        }
    }

    // JNI names are matched by vmcore.c Java_* exports; do not rename native_* methods.
    public static native void native_setVpid(int vpid);

    public static native void native_initPreload();

    public static native void native_initIoRedirect();

    public static native void native_fakeBuild();

    public static native boolean native_initBinderInterceptor();

    public static native boolean native_registerBinderInterface(String descriptor);

    public static native long[] native_binderStats();

    public static boolean isLoaded() {
        return loaded;
    }
}
