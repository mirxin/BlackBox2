//
// Crreated by Micro
//
package xin.micro.blackbox.client;
import androidx.annotation.Keep;
import android.util.Log;

public class VMCore {
    public static final String TAG = "VMCoreJava";

    private static volatile boolean loaded = false;
    public static int userId = -1;

    /** 手动加载，由调用方在合适的时机调用一次 */
    public static synchronized void load(int userId) {
        if (loaded) return;
        try {
            System.loadLibrary("vmcore");
            loaded = true;
            
            setUserId(userId);

            Log.i(TAG, "vmcore library loaded successfully");
        } catch (UnsatisfiedLinkError e) {
            Log.e(TAG, "Failed to load vmcore library", e);
            throw e;
        }
    }

    public static native void init();
    public static native void setUserId(int userId);
    public static native void setInternalDirectoryPrefix(String prefix);
    public static native void setExternalDirectoryPrefix(String prefix);

    @Keep
    public static String getRedirectPath(String path) {
        return path;
    }

}