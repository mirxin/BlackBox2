package xin.micro.blackbox.client.hook.env;

import android.content.ComponentName;

import java.util.ArrayList;
import java.util.List;

public class ClientSystemEnv {
    // 允许穿透到真实系统的包。
    private static final List<String> systemPackages = new ArrayList<>();
    private static final List<String> preInstallPackages = new ArrayList<>();

    static {
        systemPackages.add("android");
        systemPackages.add("com.google.android.webview");
        systemPackages.add("com.google.android.webview.dev");
        systemPackages.add("com.google.android.webview.beta");
        systemPackages.add("com.google.android.webview.canary");
        systemPackages.add("com.android.webview");
        systemPackages.add("com.android.camera");

        systemPackages.add("com.huawei.webview");

        preInstallPackages.add("com.huawei.hwid");
    }

    public static boolean isOpenPackage(String packageName) {
        return systemPackages.contains(packageName);
    }

    public static boolean isOpenPackage(ComponentName componentName) {
        return componentName != null && isOpenPackage(componentName.getPackageName());
    }

    public static boolean isBlackPackage(String packageName) {
        return false;
    }

    public static List<String> getPreInstallPackages() {
        return preInstallPackages;
    }
}
