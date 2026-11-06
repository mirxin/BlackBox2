package xin.micro.blackbox.dexkit;

import android.app.Application;
import android.content.pm.ApplicationInfo;
import android.util.Log;

import org.luckypray.dexkit.DexKitBridge;

/**
 * box-native 对 DexKit（{@code org.luckypray:dexkit}）的统一封装。
 *
 * <h3>为什么放在 box-native</h3>
 * DexKit 的 Java 类和它的原生库 {@code libdexkit.so} 都由 {@code :Bcore:box-native} 提供。
 * box-native 是 box-client 的依赖，二者都会被打进宿主 APK；插件（plugins/ 下的插件模块）用
 * {@code compileOnly project(':Bcore:box-native')} 编译，运行时这些类由宿主的类加载器提供，
 * 所以插件里可以直接 {@code import org.luckypray.dexkit.*}。
 *
 * <h3>为什么必须显式 {@link #loadLibrary()}</h3>
 * DexKit 2.2.0 的 AAR 里<b>没有任何</b> {@code System.loadLibrary} 调用（classes.jar 中连
 * {@code "loadLibrary"} 这个字符串都不存在），原生库不会自己加载。必须在第一次查询之前
 * 手动 {@code System.loadLibrary("dexkit")}，否则调用 {@code nativeInitDexKit} 时会抛
 * {@code UnsatisfiedLinkError}。
 *
 * <h3>典型用法</h3>
 * <pre>{@code
 * try (DexKitBridge bridge = DexKitCompat.createForApplication(guestApplication)) {
 *     MethodDataList list = bridge.findMethod(FindMethod.create()
 *             .searchPackages("com.tencent.mobileqq")
 *             .matcher(MethodMatcher.create()
 *                     .name("sendMessage")
 *                     .paramTypes(String.class, byte[].class, long.class)));
 *     for (MethodData data : list) {
 *         Log.i(TAG, data.getDeclaredClassName() + " -> " + data.getMethodSign());
 *     }
 * }
 * }</pre>
 *
 * <p>注意：{@link DexKitBridge} 构造时要解析整个 APK 的 dex，属于耗时操作，不要在主线
 * 程做，也不要每次查询都重新创建——它实现了 {@link java.io.Closeable}，用 try-with-resources
 * 或长期缓存一个实例，退出访客进程前 {@link DexKitBridge#close()} 释放原生内存。
 */
public final class DexKitCompat {

    public static final String TAG = "BoxDexKit";

    /** AAR 里的原生库名：{@code jni/<abi>/libdexkit.so}。 */
    private static final String DEXKIT_LIBRARY = "dexkit";

    private static volatile boolean sLibraryLoaded;
    private static volatile boolean sLibraryFailed;

    private DexKitCompat() {
    }

    /** 原生库是否已经成功加载。 */
    public static boolean isLibraryLoaded() {
        return sLibraryLoaded;
    }

    /**
     * 显式加载 {@code libdexkit.so}。幂等；失败后不再重试，直接返回 false。
     *
     * @return 原生库可用时返回 true
     */
    public static synchronized boolean loadLibrary() {
        if (sLibraryLoaded) {
            return true;
        }
        if (sLibraryFailed) {
            return false;
        }
        try {
            System.loadLibrary(DEXKIT_LIBRARY);
            sLibraryLoaded = true;
            Log.i(TAG, "libdexkit.so loaded");
        } catch (Throwable error) {
            // 找不到 .so（ABI 不匹配、宿主没打包原生库）或依赖库缺失都会走到这里。
            sLibraryFailed = true;
            Log.e(TAG, "unable to load libdexkit.so", error);
        }
        return sLibraryLoaded;
    }

    /**
     * 直接解析 APK 文件。多 dex / 分包都覆盖得到，但要求文件路径可见。
     *
     * @param apkPath 通常是 {@code ApplicationInfo.sourceDir}
     */
    public static DexKitBridge create(String apkPath) {
        requireLibrary();
        return DexKitBridge.create(apkPath);
    }

    /**
     * 解析内存里的 dex 字节。适合 APK 已经不在磁盘上（动态加载/内存解密）的场景。
     */
    public static DexKitBridge create(byte[][] dexBytesArray) {
        requireLibrary();
        return DexKitBridge.create(dexBytesArray);
    }

    /**
     * 通过 {@link ClassLoader} 解析它持有的 dex。
     *
     * @param classLoader      必须能转换成 {@code BaseDexClassLoader}（PathClassLoader /
     *                         DexClassLoader 都行），否则 DexKit 会抛异常
     * @param useMemoryDexFile true 时把 dex 读进内存，查询更快、占用内存更多
     */
    public static DexKitBridge create(ClassLoader classLoader, boolean useMemoryDexFile) {
        requireLibrary();
        return DexKitBridge.create(classLoader, useMemoryDexFile);
    }

    /**
     * 用访客 {@link Application} 建立 bridge。
     *
     * <p>优先走访客的 {@link ClassLoader}——它天然覆盖 split APK 和已安装的 dex；
     * 失败再退回 {@code ApplicationInfo.sourceDir}（base APK）。
     *
     * @param guestApplication 访客进程的 Application（插件通过
     *                         {@code PluginEvent.AFTER_APPLICATION_CREATE} 的第三个参数拿到）
     */
    public static DexKitBridge createForApplication(Application guestApplication) {
        if (guestApplication == null) {
            throw new IllegalArgumentException("guestApplication == null");
        }
        requireLibrary();

        ClassLoader guestClassLoader = guestApplication.getClassLoader();
        if (guestClassLoader != null) {
            try {
                return DexKitBridge.create(guestClassLoader, false);
            } catch (Throwable error) {
                Log.w(TAG, "create bridge from guest ClassLoader failed, fallback to sourceDir", error);
            }
        }

        ApplicationInfo info = guestApplication.getApplicationInfo();
        if (info == null || info.sourceDir == null) {
            throw new IllegalStateException("guest ApplicationInfo.sourceDir is unavailable");
        }
        return DexKitBridge.create(info.sourceDir);
    }

    /** 忽略异常的 {@link DexKitBridge#close()}，用于退出或重建 bridge 时清理原生内存。 */
    public static void closeQuietly(DexKitBridge bridge) {
        if (bridge == null) {
            return;
        }
        try {
            bridge.close();
        } catch (Throwable error) {
            Log.w(TAG, "close DexKitBridge failed", error);
        }
    }

    private static void requireLibrary() {
        if (!loadLibrary()) {
            throw new IllegalStateException("libdexkit.so is unavailable: check that the DexKit "
                    + "AAR is packaged for this ABI (box-native only builds arm64-v8a)");
        }
    }
}
