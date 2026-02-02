package top.niunaijun.blackbox.utils;
import android.os.Build;
import android.os.Process;

/**
 * @author Micro
 * 零耦合文件 :)
 */
public class ProcessUtils {
    public static boolean is64Bit() {
        if (isM()) {
            return Process.is64Bit();
        } else {
            return Build.CPU_ABI.equals("arm64-v8a");
        }
    }

    // 6
    public static boolean isM() {
        return Build.VERSION.SDK_INT >= Build.VERSION_CODES.M;
    }
}
