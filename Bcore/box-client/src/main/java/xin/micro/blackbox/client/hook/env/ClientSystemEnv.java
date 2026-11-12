package xin.micro.blackbox.client.hook.env;

import android.content.ComponentName;

import java.util.ArrayList;
import java.util.List;



/**
 * Created by Milk on 4/21/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class ClientSystemEnv {
    private static final List<String> systemPackages = new ArrayList<>();
    private static final List<String> suPackages = new ArrayList<>();
    private static final List<String> preInstallPackages = new ArrayList<>();

    static {
        systemPackages.add("android");
        systemPackages.add("com.google.android.webview");
        systemPackages.add("com.google.android.webview.dev");
        systemPackages.add("com.google.android.webview.beta");
        systemPackages.add("com.google.android.webview.canary");
        systemPackages.add("com.android.webview");
        systemPackages.add("com.android.camera");

        // 华为
        systemPackages.add("com.huawei.webview");

        // su
        suPackages.add("com.noshufou.android.su");
        suPackages.add("com.noshufou.android.su.elite");
        suPackages.add("eu.chainfire.supersu");
        suPackages.add("com.koushikdutta.superuser");
        suPackages.add("com.thirdparty.superuser");
        suPackages.add("com.yellowes.su");

        preInstallPackages.add("com.huawei.hwid");
    }

    public static boolean isOpenPackage(String packageName) {
        return systemPackages.contains(packageName);
    }

    public static boolean isOpenPackage(ComponentName componentName) {
        return componentName != null && isOpenPackage(componentName.getPackageName());
    }

    public static boolean isBlackPackage(String packageName) {
        //暂时绕过
        // if (BlackBoxCore.get().isHideRoot() && suPackages.contains(packageName)) {
        //     return true;
        // }
        return false;
    }

    public static List<String> getPreInstallPackages() {
        return preInstallPackages;
    }
}
