package xin.micro.blackbox.client.hook.env;

import android.content.pm.ApplicationInfo;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;

import mirror.android.ddm.DdmHandleAppName;
import mirror.android.ddm.DdmHandleAppNameJBMR1;
import mirror.dalvik.system.VMRuntime;

/**
 * @author Lody
 * <p>
 * <p/>
 * Runtime Environment for App.
 */
public class VirtualRuntime {

    private static final Handler uiHandler = new Handler(Looper.getMainLooper());

    private static String initialPackageName;
    private static String processName;

    public static Handler getUiHandler() {
        return uiHandler;
    }

    public static String getProcessName() {
        return processName;
    }

    public static String getInitialPackageName() {
        return initialPackageName;
    }

    public static void setupRuntime(String processName, ApplicationInfo appInfo) {
        if (VirtualRuntime.processName != null) {
            return;
        }
        initialPackageName = appInfo.packageName;
        VirtualRuntime.processName = processName;
        mirror.android.os.Process.setArgV0.call(processName);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.JELLY_BEAN_MR1) {
            DdmHandleAppNameJBMR1.setAppName.call(processName, 0);
        } else {
            DdmHandleAppName.setAppName.call(processName);
        }
    }

    public static <T> T crash(Throwable e) throws RuntimeException {
        e.printStackTrace();
        throw new RuntimeException("transact remote server failed", e);
    }

    public static boolean is64bit() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.LOLLIPOP) {
            return false;
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
            return Process.is64Bit();
        }
        return VMRuntime.is64Bit.call(VMRuntime.getRuntime.call());

    }

    public static void exit() {
        Process.killProcess(android.os.Process.myPid());
    }


    public static boolean isArt() {
        return System.getProperty("java.vm.version").startsWith("2");
    }
}
