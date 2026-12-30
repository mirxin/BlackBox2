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
package xin.micro.blackbox.server.pm;

import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.os.Build;

import java.io.File;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Locale;

import xin.micro.blackbox.entity.pm.BPackage;
import xin.micro.blackbox.server.ServiceCore;
import xin.micro.blackbox.utils.Slog;

/**
 * 拆分 APK（App Bundle 的 split APK）支持。
 * <p>
 * 从 Google Play 或 App Bundle 安装的应用，代码和资源会被拆成
 * base.apk + split_config.xxhdpi.apk / split_config.en.apk / split_config.arm64_v8a.apk 等。
 * 只加载 base.apk 时资源表是不完整的：那些只存在于某个 config split 里的资源条目，在
 * base.apk 的 resources.arsc 里连名字都没有，运行时就会变成
 * <pre>
 * Resources$NotFoundException: Unable to find resource ID #0x7f08xxxx
 *   → InflateException: Binary XML file ... Error inflating class androidx.appcompat.widget.SwitchCompat
 * </pre>
 * 典型场景就是 appcompat 的 switch thumb 这类 selector，指向 density split 里的 drawable。
 * <p>
 * 这里不把 split 路径写死进虚拟包配置文件（设备上的 /data/app 路径会变，而且配置文件是
 * Parcel 序列化的，加字段会让老用户的配置反序列化错位），而是需要的时候解析一次，缓存到
 * {@link BPackage#splitCodePaths} 这种 transient 字段里，再写回生成出来的 ApplicationInfo。
 * framework 侧只要 ApplicationInfo 的 splitSourceDirs / splitPublicSourceDirs 有值，
 * LoadedApk 就会把 split 一起加进 Resources 的 AssetManager 和类加载路径。
 */
public final class SplitApkCompat {

    private static final String TAG = "SplitApkCompat";

    private static final String[] EMPTY = new String[0];

    /**
     * 防止 PackageManager 查询被再次路由回虚拟包管理服务时无限递归。
     */
    private static final ThreadLocal<Boolean> RESOLVING = new ThreadLocal<>();

    private SplitApkCompat() {
    }

    /**
     * 取得 {@code baseCodePath} 对应的 split APK 路径，没有则返回空数组。
     * 结果会缓存在 {@code pkg} 的 transient 字段里，base apk 变了会自动重新查询。
     */
    public static String[] resolve(BPackage pkg, String baseCodePath) {
        if (pkg == null || baseCodePath == null) {
            return EMPTY;
        }
        if (baseCodePath.equals(pkg.splitCodePathsBase)) {
            return pkg.splitCodePaths != null ? pkg.splitCodePaths : EMPTY;
        }
        if (Boolean.TRUE.equals(RESOLVING.get())) {
            return EMPTY;
        }
        String[] splitPaths = EMPTY;
        RESOLVING.set(Boolean.TRUE);
        try {
            splitPaths = querySplitPaths(pkg, baseCodePath);
        } catch (Throwable e) {
            Slog.w(TAG, "unable to resolve split apks of " + pkg.packageName, e);
        } finally {
            RESOLVING.remove();
        }
        // Slog.i(TAG, "split apks of " + pkg.packageName + " (base " + baseCodePath + "): "
        //         + Arrays.toString(splitPaths));
        pkg.splitCodePaths = splitPaths;
        pkg.splitCodePathsBase = baseCodePath;
        return splitPaths;
    }

    /**
     * 把 split 路径写进 ApplicationInfo。
     * <p>
     * splitSourceDirs / splitPublicSourceDirs 都是 API 21 起就有的公开字段，直接赋值即可；
     * 用反射镜像反而多一层“字段在某台设备上取不到就静默失效”的风险。
     */
    public static void applyTo(ApplicationInfo applicationInfo, String[] splitPaths) {
        if (applicationInfo == null) {
            return;
        }
        String[] splits = splitPaths == null || splitPaths.length == 0 ? null : splitPaths;
        applicationInfo.splitSourceDirs = splits;
        applicationInfo.splitPublicSourceDirs = splits;
        // 故意不填 splitNames：LoadedApk 只有在 splitNames 非空时才会走
        // requestsIsolatedSplitLoading() 的 SplitDependencyLoader 分支，那套逻辑还要求
        // splitDependencies 字段，对虚拟环境没有意义，反而可能在构造时 NPE。
        applicationInfo.splitNames = null;
    }

    private static String[] querySplitPaths(BPackage pkg, String baseCodePath) {
        ApplicationInfo deviceApplication = null;
        try {
            // 服务端进程里的 PackageManager 是真实系统的，能查到这个应用实际安装的 split。
            deviceApplication = ServiceCore.getPackageManager()
                    .getApplicationInfo(pkg.packageName, 0);
        } catch (Throwable e) {
            // 设备上没装这个包（比如从外部 APK 文件安装）。
            Slog.i(TAG, "package " + pkg.packageName + " is not installed on device: " + e);
        }
        if (deviceApplication != null) {
            String[] splitDirs = deviceApplication.splitSourceDirs;
            if (splitDirs == null || splitDirs.length == 0) {
                splitDirs = deviceApplication.splitPublicSourceDirs;
            }
            if (splitDirs != null && splitDirs.length > 0) {
                if (!isSameBaseApk(deviceApplication, pkg, baseCodePath)) {
                    Slog.w(TAG, "installed base apk of " + pkg.packageName + " ("
                            + deviceApplication.sourceDir + ") differs from virtual base apk ("
                            + baseCodePath + "), skip split apks");
                    return EMPTY;
                }
                ArrayList<String> existing = new ArrayList<>(splitDirs.length);
                for (String splitDir : splitDirs) {
                    if (splitDir == null) {
                        continue;
                    }
                    File file = new File(splitDir);
                    if (!file.isFile() || !file.canRead()) {
                        Slog.w(TAG, "split apk is not readable: " + splitDir);
                        continue;
                    }
                    if (!isBesideBaseApk(splitDir, baseCodePath)) {
                        Slog.w(TAG, "split apk is not beside the base apk being loaded: " + splitDir);
                        continue;
                    }
                    existing.add(splitDir);
                }
                if (!existing.isEmpty()) {
                    return existing.toArray(new String[0]);
                }
            }
        }
        // 最后兜底：split 一定和 base.apk 躺在同一个目录里，直接扫目录，
        // 不依赖 PackageManager 是否对包的「非所有者」隐藏了 split 字段。
        return scanNearbySplitApks(baseCodePath);
    }

    /**
     * split 必须和实际加载的 base.apk 躺在同一个目录。
     * <p>
     * 访客进程里 vmpreload 的 io redirect 会把 /data/app 下的路径重定向进虚拟目录，只有
     * base.apk 和 split_*.apk 这类真实安装包路径是放行的。所以和 base.apk 同目录的 split
     * 才能保证在访客进程里读得到；读不到的 split 会让 ResourcesManager 预加载失败，
     * createPackageContext 直接抛 NameNotFoundException，比缺资源更严重。
     */
    private static boolean isBesideBaseApk(String splitDir, String baseCodePath) {
        File baseParent = new File(baseCodePath).getParentFile();
        File splitParent = new File(splitDir).getParentFile();
        return baseParent != null && baseParent.equals(splitParent);
    }

    /**
     * 扫 base.apk 所在目录里的 split APK。bundletool 打出来的 split 一律以 "split" 开头
     * （split_config.xxhdpi.apk / split_config.arm64_v8a.apk …），同目录不会有别的 apk。
     */
    private static String[] scanNearbySplitApks(String baseCodePath) {
        File parent = new File(baseCodePath).getParentFile();
        if (parent == null) {
            return EMPTY;
        }
        File[] files = parent.listFiles();
        if (files == null) {
            return EMPTY;
        }
        Arrays.sort(files);
        ArrayList<String> splits = new ArrayList<>(files.length);
        for (File file : files) {
            String name = file.getName().toLowerCase(Locale.ROOT);
            if (!name.startsWith("split") || !name.endsWith(".apk")) {
                continue;
            }
            if (!file.isFile() || !file.canRead()) {
                continue;
            }
            splits.add(file.getAbsolutePath());
        }
        return splits.isEmpty() ? EMPTY : splits.toArray(new String[0]);
    }

    /**
     * 判断设备上安装的 base.apk 和虚拟环境里用的是不是同一份安装包。
     * <p>
     * 直接从已安装应用列表安装时两者是同一个文件；从外部 APK 安装时 BlackBox 会把
     * base.apk 拷进虚拟目录，路径就不一样了。只有版本号和大小都一致才认为是同一份，
     * 不然不同版本的 split 混进来会让资源 id 对不上。
     */
    private static boolean isSameBaseApk(ApplicationInfo deviceApplication, BPackage pkg,
                                         String baseCodePath) {
        String deviceBasePath = deviceApplication.sourceDir;
        if (deviceBasePath == null) {
            return false;
        }
        if (deviceBasePath.equals(baseCodePath)) {
            return true;
        }
        // ApplicationInfo 没有 versionCode 字段，版本号在 PackageInfo 里，
        // 需要向 PackageManager 再查一次。
        long deviceVersionCode;
        try {
            PackageManager pm = ServiceCore.getPackageManager();
            PackageInfo devicePackageInfo = pm.getPackageInfo(
                    deviceApplication.packageName, 0);
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
                deviceVersionCode = devicePackageInfo.getLongVersionCode();
            } else {
                deviceVersionCode = devicePackageInfo.versionCode;
            }
        } catch (Throwable e) {
            // 查不到版本号就无法确认是同一份安装包，保守返回 false。
            return false;
        }
        if (deviceVersionCode != pkg.versionCode) {
            return false;
        }
        File deviceBase = new File(deviceBasePath);
        File virtualBase = new File(baseCodePath);
        return deviceBase.isFile() && virtualBase.isFile()
                && deviceBase.length() == virtualBase.length();
    }
}
