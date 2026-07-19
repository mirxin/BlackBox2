package xin.micro.blackboxa.bean;

import android.graphics.drawable.Drawable;

public class AppInfo {
    private final String name;
    private final Drawable icon;
    private final String packageName;
    private final String sourceDir;

    public AppInfo(String name, Drawable icon, String packageName, String sourceDir) {
        this.name = name;
        this.icon = icon;
        this.packageName = packageName;
        this.sourceDir = sourceDir;
    }

    public String getName() {
        return name;
    }

    public Drawable getIcon() {
        return icon;
    }

    public String getPackageName() {
        return packageName;
    }

    public String getSourceDir() {
        return sourceDir;
    }
}
