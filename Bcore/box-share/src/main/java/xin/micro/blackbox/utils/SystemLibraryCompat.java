package xin.micro.blackbox.utils;

import android.content.pm.ApplicationInfo;
import android.os.Build;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.lang.reflect.Field;
import java.util.Enumeration;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

import dalvik.system.PathClassLoader;
import xin.micro.blackbox.BEnvironmentX;

/**
 * 系统库自动注入。
 *
 * <p>背景：Android 从 API 28 起把 org.apache.http 从 bootclasspath 移除，改由
 * {@code /system/framework/org.apache.http.legacy.jar} 这个 shared library 提供。
 * 应用要么在 manifest 里声明 {@code <uses-library android:name="org.apache.http.legacy"/>}，
 * 要么 targetSdk &lt; 28 由系统自动挂载。虚拟引擎里的 vapp 由 BlackBox 自己生成
 * {@link ApplicationInfo}，framework 拿不到真实的 uses-library 信息，于是老应用在
 * Android 9+（尤其是 12+）运行时会 {@code NoClassDefFoundError: org.apache.http...}。
 *
 * <p>另外 Android 12+ 的 {@code LoadedApk#makePaths} 只把 sharedLibraryFiles 里
 * <b>以 .apk 结尾</b>的路径加入 ClassLoader 的 dex path，旧的直接塞 .jar 的写法会静默失效。
 * 所以这里统一把系统库落地成 {@code *.apk}（内容是系统自带的 dex jar），再通过
 * sharedLibraryFiles 交给 framework；如果某些 ROM 仍然不生效，客户端会退化为
 * 直接挂到 vapp ClassLoader 的 parent 上兜底。
 */
public final class SystemLibraryCompat {

    private static final String TAG = "SystemLibraryCompat";

    /** apache http legacy 的 uses-library 名。 */
    public static final String APACHE_HTTP_LEGACY = "org.apache.http.legacy";

    /** junit 的 uses-library 名（历史遗留）。 */
    public static final String JUNIT_LIBRARY = "junit";

    /** 历史上通过 uses-library 依赖 junit 的测试运行时。 */
    public static final String ANDROID_TEST_RUNNER = "android.test.runner";

    /** 用来判断 apache http 是否已经可用的探针类（就是崩溃日志里的那个类）。 */
    private static final String APACHE_HTTP_PROBE = "org.apache.http.entity.StringEntity";

    /**
     * 系统里 org.apache.http.legacy 的各种可能位置。
     * AOSP 从 Android 9 到 16 都会构建 java_sdk_library "org.apache.http.legacy"，
     * 一般落在 /system/framework/org.apache.http.legacy.jar。
     */
    private static final String[] APACHE_HTTP_SOURCES = new String[]{
            "/system/framework/org.apache.http.legacy.jar",
            "/system/framework/org.apache.http.legacy.boot.jar",
            "/system_ext/framework/org.apache.http.legacy.jar",
            "/system/framework/org.apache.http.legacy.apk",
    };

    private static final Object sLock = new Object();
    private static boolean sApacheHttpResolved;
    private static File sApacheHttpDex;

    private SystemLibraryCompat() {
    }

    // ---------------------------------------------------------------------
    // 服务端：生成虚拟应用 ApplicationInfo 时按需注入
    // ---------------------------------------------------------------------

    /**
     * 根据 vapp 的需求把系统库写进 {@link ApplicationInfo#sharedLibraryFiles}。
     *
     * @param info         虚拟应用的 ApplicationInfo
     * @param usesLibraries         manifest 里 required 的 uses-library
     * @param usesOptionalLibraries manifest 里 optional 的 uses-library
     */
    public static void injectSystemLibraries(ApplicationInfo info,
                                             List<String> usesLibraries,
                                             List<String> usesOptionalLibraries) {
        if (info == null) {
            return;
        }
        LinkedHashSet<String> files = new LinkedHashSet<>();
        if (info.sharedLibraryFiles != null) {
            for (String path : info.sharedLibraryFiles) {
                // sharedLibraryFiles 是会被持久化在 BPackage 里的。旧版本注入过的
                // junit / apache 条目不会因为这里不再注入就消失，必须主动清掉，
                // 否则 guest 的 ClassLoader dex path 会一直带着宿主包名的路径。
                if (isManagedSharedLibrary(path)) {
                    continue;
                }
                files.add(path);
            }
        }

        if (needsApacheHttpLegacy(info, usesLibraries, usesOptionalLibraries)) {
            File dex = getApacheHttpLegacyDex();
            if (dex != null) {
                files.add(dex.getAbsolutePath());
            }
        }

        if (needsJUnit(usesLibraries, usesOptionalLibraries)) {
            File junit = BEnvironmentX.JUNIT_JAR;
            if (junit != null && junit.exists()) {
                ensureReadOnly(junit);
                files.add(junit.getAbsolutePath());
            }
        }

        info.sharedLibraryFiles = files.toArray(new String[0]);
    }

    /**
     * 是否是 BlackBox 自己曾经塞进 sharedLibraryFiles 的落地文件。
     *
     * <p>这些条目会被 framework 挂到 guest ClassLoader 的 dex path 上，路径里带宿主
     * 包名（{@code /data/user/0/<host>/virtual/...}），真机上绝不会出现。加固壳遍历
     * ClassLoader 时就会判定 "Unsupported class loader" 并拒绝注册 native —— MT 管理器
     * 正是倒在 {@code l.ۢ.<clinit>} 上。因为 sharedLibraryFiles 会持久化，所以这里要
     * 无条件把它们从旧记录里剔除，再由下面的逻辑决定是否重新加回去。
     */
    private static boolean isManagedSharedLibrary(String path) {
        if (path == null) {
            return false;
        }
        File apache = BEnvironmentX.SystemLibrary.getDexFile(APACHE_HTTP_LEGACY);
        if (apache != null && path.equals(apache.getAbsolutePath())) {
            return true;
        }
        File junit = BEnvironmentX.JUNIT_JAR;
        if (junit != null && path.equals(junit.getAbsolutePath())) {
            return true;
        }
        // 旧版本用的是 junit.jar，文件名对不上，单独按名字兜一次。
        String name = new File(path).getName();
        return "junit.jar".equals(name) || "junit.apk".equals(name);
    }

    /**
     * junit 注入总开关，默认关闭。
     *
     * <p>这是历史包袱：junit.apk 会被挂进 **每一个** vapp 的 ClassLoader，dex path 里
     * 于是多出一条 {@code /data/user/0/<宿主包名>/virtual/cache/junit.apk} —— 这是
     * 真机上绝不会出现的东西。加固壳遍历自己的 ClassLoader 时就会判定
     * "Unsupported class loader" 并拒绝注册 native（MT 管理器正是倒在这里）。
     *
     * <p>确实需要 junit 的老应用（manifest 声明 junit / android.test.runner）再把这里
     * 打开即可。
     */
    private static final boolean INJECT_JUNIT = false;

    /**
     * 是否需要给 vapp 挂 junit。
     */
    public static boolean needsJUnit(List<String> usesLibraries,
                                     List<String> usesOptionalLibraries) {
        if (!INJECT_JUNIT) {
            return false;
        }
        return contains(usesLibraries, JUNIT_LIBRARY)
                || contains(usesOptionalLibraries, JUNIT_LIBRARY)
                || contains(usesLibraries, ANDROID_TEST_RUNNER)
                || contains(usesOptionalLibraries, ANDROID_TEST_RUNNER);
    }

    /**
     * 是否因为 manifest 声明了 {@code <uses-library org.apache.http.legacy>} 就注入。
     *
     * <p>默认关闭：Android 12+ 的 {@code LoadedApk#makePaths} 只把 sharedLibraryFiles
     * 里以 {@code .apk} 结尾的路径加进 dex path，而系统自带的是
     * {@code /system/framework/org.apache.http.legacy.jar}（{@code .jar}）—— 也就是说
     * 真机上"声明了 uses-library"同样不会让这些类可见。BlackBox 再额外塞一个自制
     * {@code .apk} 进去，只会让 guest 的 ClassLoader dex path 多出一条宿主包名的路径，
     * 反而变成虚拟环境指纹。targetSdk &lt; 28 的老应用依旧照常注入。
     */
    private static final boolean INJECT_APACHE_ON_DECLARED = false;

    /**
     * 判断 vapp 是否需要 apache http legacy：
     * <ul>
     *     <li>targetSdk &lt; 28，系统历史上会自动为其挂载该库（BlackBox 需要补回来）；或</li>
     *     <li>manifest 显式声明了 uses-library，且 {@link #INJECT_APACHE_ON_DECLARED} 打开。</li>
     * </ul>
     */
    public static boolean needsApacheHttpLegacy(ApplicationInfo info,
                                                List<String> usesLibraries,
                                                List<String> usesOptionalLibraries) {
        if (INJECT_APACHE_ON_DECLARED
                && (contains(usesLibraries, APACHE_HTTP_LEGACY)
                    || contains(usesOptionalLibraries, APACHE_HTTP_LEGACY))) {
            return true;
        }
        return info != null
                && info.targetSdkVersion > 0
                && info.targetSdkVersion < Build.VERSION_CODES.P;
    }

    // ---------------------------------------------------------------------
    // 客户端：sharedLibraryFiles 没生效时兜底注入
    // ---------------------------------------------------------------------

    /**
     * 在 vapp ClassLoader 创建之后、应用类被大量加载之前调用。
     * <p>
     * 只有服务端已经把 apache http 写进 {@link ApplicationInfo#sharedLibraryFiles}
     * （即 {@link #needsApacheHttpLegacy} 判定该应用需要）时才会兜底：如果 framework
     * 仍然没能把它挂进 ClassLoader（部分 ROM / 版本差异），就把它挂到 vapp
     * ClassLoader 的 parent 上。
     * <p>
     * 这里先探测再注入：如果应用自己打包了 apache http（或 framework 已经加载成功），
     * 探测会成功，就不会重复注入，避免父加载器覆盖应用自带的实现。
     */
    public static void ensureApacheHttpLoaded(ApplicationInfo info, ClassLoader appClassLoader) {
        if (info == null || appClassLoader == null) {
            return;
        }
        if (!sharedLibraryFilesContain(info, BEnvironmentX.SystemLibrary.getDexFile(APACHE_HTTP_LEGACY))) {
            // 服务端没有判定需要该库，不做任何注入，避免影响不需要的应用
            return;
        }
        if (canResolve(appClassLoader, APACHE_HTTP_PROBE)) {
            return;
        }
        File dex = getApacheHttpLegacyDex();
        if (dex == null) {
            Slog.w(TAG, "apache http legacy not found on this device, skip injection");
            return;
        }
        try {
            ClassLoader originalParent = appClassLoader.getParent();
            PathClassLoader injected = new PathClassLoader(dex.getAbsolutePath(), originalParent);
            if (!canResolve(injected, APACHE_HTTP_PROBE)) {
                Slog.w(TAG, "apache http dex is not loadable: " + dex);
                return;
            }
            Field parentField = ClassLoader.class.getDeclaredField("parent");
            parentField.setAccessible(true);
            parentField.set(appClassLoader, injected);
            Slog.i(TAG, "injected apache http legacy into " + appClassLoader
                    + " via " + dex.getAbsolutePath());
        } catch (Throwable e) {
            Slog.w(TAG, "inject apache http legacy failed", e);
        }
    }

    private static boolean sharedLibraryFilesContain(ApplicationInfo info, File file) {
        String[] files = info.sharedLibraryFiles;
        if (files == null || file == null) {
            return false;
        }
        String path = file.getAbsolutePath();
        for (String item : files) {
            if (path.equals(item)) {
                return true;
            }
        }
        return false;
    }

    private static boolean canResolve(ClassLoader cl, String className) {
        try {
            cl.loadClass(className);
            return true;
        } catch (Throwable ignored) {
            return false;
        }
    }

    // ---------------------------------------------------------------------
    // 系统库落地（从 /system 拷贝成 *.apk）
    // ---------------------------------------------------------------------

    /**
     * 返回已落地好的 apache http dex 文件（以 .apk 结尾），失败返回 null。
     * 同一个进程内只解析/拷贝一次。
     */
    public static File getApacheHttpLegacyDex() {
        synchronized (sLock) {
            if (sApacheHttpResolved) {
                return sApacheHttpDex;
            }
            sApacheHttpResolved = true;
            File target = BEnvironmentX.SystemLibrary.getDexFile(APACHE_HTTP_LEGACY);
            if (isUsableDex(target)) {
                ensureReadOnly(target);
                sApacheHttpDex = target;
                return sApacheHttpDex;
            }

            File source = findFirstUsableSource(APACHE_HTTP_SOURCES);
            if (source == null) {
                Slog.w(TAG, "org.apache.http.legacy not found on device");
                return null;
            }
            if (!copyAsDex(source, target)) {
                return null;
            }
            sApacheHttpDex = target;
            Slog.i(TAG, "materialized " + source + " -> " + target);
            return sApacheHttpDex;
        }
    }

    private static File findFirstUsableSource(String[] paths) {
        for (String path : paths) {
            File file = new File(path);
            if (isUsableDex(file)) {
                return file;
            }
        }
        return null;
    }

    /** 文件必须存在、可读，并且是一个包含 dex 的 zip（framework 的平台 jar 就是这种格式）。 */
    private static boolean isUsableDex(File file) {
        if (file == null || !file.isFile() || !file.canRead() || file.length() <= 0) {
            return false;
        }
        ZipFile zip = null;
        try {
            zip = new ZipFile(file);
            Enumeration<? extends ZipEntry> entries = zip.entries();
            while (entries.hasMoreElements()) {
                ZipEntry entry = entries.nextElement();
                if (entry.getName().endsWith(".dex")) {
                    return true;
                }
            }
        } catch (Throwable ignored) {
            // 不是合法 zip / 不是 dex
        } finally {
            closeQuietly(zip);
        }
        return false;
    }

    private static boolean copyAsDex(File source, File target) {
        File dir = target.getParentFile();
        if (dir != null && !dir.exists() && !dir.mkdirs()) {
            Slog.w(TAG, "create dir failed: " + dir);
            return false;
        }
        File tmp = new File(target.getAbsolutePath() + ".tmp");
        FileInputStream in = null;
        FileOutputStream out = null;
        try {
            in = new FileInputStream(source);
            out = new FileOutputStream(tmp);
            byte[] buffer = new byte[64 * 1024];
            int len;
            while ((len = in.read(buffer)) != -1) {
                out.write(buffer, 0, len);
            }
            out.flush();
            out.getFD().sync();
        } catch (Throwable e) {
            Slog.w(TAG, "copy system library failed: " + source, e);
            closeQuietly(out);
            closeQuietly(in);
            //noinspection ResultOfMethodCallIgnored
            tmp.delete();
            return false;
        } finally {
            closeQuietly(out);
            closeQuietly(in);
        }
        if (!isUsableDex(tmp)) {
            //noinspection ResultOfMethodCallIgnored
            tmp.delete();
            return false;
        }
        //noinspection ResultOfMethodCallIgnored
        target.delete();
        if (!tmp.renameTo(target)) {
            //noinspection ResultOfMethodCallIgnored
            tmp.delete();
            return false;
        }
        // Android 14+ (ART) 拒绝加载当前 uid 可写 (access(W_OK)==0) 的 dex：
        //   "Writable dex file '...' is not allowed."
        // vapp 自己的 base.apk 在 CopyExecutor 里也被 chmod 成 0444，这里保持一致。
        ensureReadOnly(target);
        return true;
    }

    /** 去掉属主/组/其他的写权限，避免 Android 14+ 的 writable-dex 安全检查。 */
    public static void ensureReadOnly(File file) {
        if (file == null || !file.exists()) {
            return;
        }
        try {
            FileUtils.chmod(file.getAbsolutePath(),
                    FileUtils.FileMode.MODE_IRUSR
                            | FileUtils.FileMode.MODE_IRGRP
                            | FileUtils.FileMode.MODE_IROTH);
        } catch (Throwable e) {
            Slog.w(TAG, "chmod read-only failed: " + file, e);
        }
    }

    private static boolean contains(List<String> list, String value) {
        return list != null && list.contains(value);
    }

    private static void closeQuietly(ZipFile zip) {
        if (zip != null) {
            try {
                zip.close();
            } catch (IOException ignored) {
            }
        }
    }

    private static void closeQuietly(InputStream in) {
        if (in != null) {
            try {
                in.close();
            } catch (IOException ignored) {
            }
        }
    }

    private static void closeQuietly(FileOutputStream out) {
        if (out != null) {
            try {
                out.close();
            } catch (IOException ignored) {
            }
        }
    }
}
