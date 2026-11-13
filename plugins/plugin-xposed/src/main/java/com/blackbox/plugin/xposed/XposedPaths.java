package xin.micro.blackbox.xposed;

import java.io.File;

import xin.micro.blackbox.BEnvironmentX;

/**
 * Xposed 运行期用到的全部路径。
 *
 * <p>根目录是虚拟树里的 {@code <virtual>/cache/xposed/}（即
 * {@link BEnvironmentX.PrivateRoot.Cache#getDir()} 下的 {@code xposed}）。它是
 * <b>整个宿主共享</b>的一份配置：所有访客进程读同一个 {@code config.json}，
 * 模块归档也只有一份，作用域由配置里的 scope 决定，不按访客拷贝。</p>
 *
 * <pre>
 * &lt;virtual&gt;/cache/xposed/
 * ├── config.json          启动时读取的配置（唯一入口）
 * ├── &lt;id&gt;.apk             模块归档（Xposed 模块就是普通 APK）
 * ├── lib/&lt;id&gt;/            从模块 APK 里解出来的 lib/arm64-v8a/*.so
 * ├── odex/&lt;id&gt;/           DexClassLoader 的优化目录（每个模块一份）
 * └── prefs/                XSharedPreferences 读取的 XML 目录
 * </pre>
 */
public final class XposedPaths {
    private static final String ROOT = "xposed";
    private static final String CONFIG = "config.json";

    private XposedPaths() {
    }

    /** {@code <virtual>/cache/xposed/} */
    public static File root() {
        return new File(BEnvironmentX.PrivateRoot.Cache.getDir(), ROOT);
    }

    /** {@code <virtual>/cache/xposed/config.json} */
    public static File configFile() {
        return new File(root(), CONFIG);
    }

    /**
     * 模块归档所在目录。用户要求的布局是 {@code cache/xposed/xxx.apk}，
     * 因此模块 APK 与 config.json 同处根目录，不额外建子目录。
     */
    public static File modulesDir() {
        return root();
    }

    /** 模块 APK：{@code <root>/<apkName>} */
    public static File moduleApk(String apkName) {
        return new File(root(), apkName);
    }

    /** DexClassLoader 的 odex 目录 */
    public static File odexDir(String moduleId) {
        return new File(new File(root(), "odex"), moduleId);
    }

    /**
     * APK 副本目录。
     *
     * <p>正常情况下不需要它 —— 模块 APK 会被 chmod 成只读直接加载。只有 chmod
     * 不生效（只读挂载 / 权限受限）时，才把 APK 复制到这里再用。不能复用
     * {@link #odexDir(String)}：那是 {@code DexClassLoader} 的 dex 输出目录，
     * 里面出现 {@code .apk} 会被 ART 当成待优化产物扫到。</p>
     */
    public static File dexCopyDir(String moduleId) {
        return new File(new File(root(), "dex"), moduleId);
    }

    /** 从模块 APK 解出来的 native 库目录，同时作为 DexClassLoader 的 nativeLibraryDir */
    public static File nativeDir(String moduleId) {
        return new File(new File(root(), "lib"), moduleId);
    }

    /** XSharedPreferences 的 XML 根目录 */
    public static File prefsDir() {
        return new File(root(), "prefs");
    }
}
