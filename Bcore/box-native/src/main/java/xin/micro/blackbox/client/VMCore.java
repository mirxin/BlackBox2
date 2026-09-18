//
// Crreated by Micro
//
package xin.micro.blackbox.client;
import androidx.annotation.Keep;
import android.util.Log;

public class VMCore {
    public static final String TAG = "VMCoreJava";

    private static volatile boolean loaded = false;

    /** 手动加载，由调用方在合适的时机调用一次 */
    public static synchronized void load() {
        if (loaded) return;
        try {
            System.loadLibrary("vmcore");
            loaded = true;
            Log.i(TAG, "vmcore library loaded successfully");
        } catch (UnsatisfiedLinkError e) {
            Log.e(TAG, "Failed to load vmcore library", e);
            throw e;
        }
    }

    public static native void init();

    @Keep
    public static String getRedirectPath(String path) {
        return path;
    }
}