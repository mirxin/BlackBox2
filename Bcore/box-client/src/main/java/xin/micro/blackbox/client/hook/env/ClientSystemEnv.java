/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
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
