package com.blackbox.plugin.xposed.manage;

import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;

import java.text.Collator;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.List;

/**
 * 列出设备上已安装的应用，供作用域选择界面使用。
 *
 * <p>只读 {@link PackageManager#getInstalledApplications(int)}，不加载任何应用代码。
 * 清单权限由宿主 {@code AndroidManifest} 里的 {@code QUERY_ALL_PACKAGES} 提供；
 * 拿不到清单时（缺权限的 ROM / 用户限制了可见性）返回空列表而不是抛异常 ——
 * 界面会退化成「只能手动输入包名」，这仍然可用。</p>
 */
public final class InstalledAppScanner {

    /** 一个可选的作用域条目。 */
    public static final class AppEntry {
        private final String packageName;
        private final String label;
        private final boolean system;

        AppEntry(String packageName, String label, boolean system) {
            this.packageName = packageName;
            this.label = label;
            this.system = system;
        }

        public String getPackageName() {
            return packageName;
        }

        /** 应用显示名；取不到时退回包名。 */
        public String getLabel() {
            return label;
        }

        /** 是否系统应用（界面上排在后面，正常不会被 Xposed 模块当作目标）。 */
        public boolean isSystem() {
            return system;
        }
    }

    private InstalledAppScanner() {
    }

    /**
     * 扫出全部已安装应用，按显示名排序，用户应用在前。
     */
    public static List<AppEntry> scan(Context context) {
        List<AppEntry> apps = new ArrayList<>();
        if (context == null) {
            return apps;
        }
        PackageManager packageManager = context.getPackageManager();
        List<ApplicationInfo> infos;
        try {
            infos = packageManager.getInstalledApplications(0);
        } catch (Throwable t) {
            // 部分 ROM 在受限用户 / 工作资料下会直接抛
            return apps;
        }
        if (infos == null) {
            return apps;
        }
        for (ApplicationInfo info : infos) {
            if (info == null || info.packageName == null) {
                continue;
            }
            String label = info.packageName;
            try {
                CharSequence text = packageManager.getApplicationLabel(info);
                if (text != null && text.length() > 0) {
                    label = text.toString();
                }
            } catch (Throwable ignored) {
                // 取不到名字就用包名，不影响勾选
            }
            boolean system = (info.flags & ApplicationInfo.FLAG_SYSTEM) != 0;
            apps.add(new AppEntry(info.packageName, label, system));
        }
        final Collator collator = Collator.getInstance();
        Collections.sort(apps, new Comparator<AppEntry>() {
            @Override
            public int compare(AppEntry left, AppEntry right) {
                if (left.isSystem() != right.isSystem()) {
                    return left.isSystem() ? 1 : -1;
                }
                int byLabel = collator.compare(left.getLabel(), right.getLabel());
                if (byLabel != 0) {
                    return byLabel;
                }
                return left.getPackageName().compareToIgnoreCase(right.getPackageName());
            }
        });
        return apps;
    }
}
