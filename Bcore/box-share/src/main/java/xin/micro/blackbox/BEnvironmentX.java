package xin.micro.blackbox;

// @formatter:off

import java.io.File;
import java.util.Locale;

import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.FileUtils;

/**
 * 目录结构树：
 * 
 * virtual/ (sVirtualRoot)
 * ├── system/ (System)
 * │ ├── user.conf (UserInfo)
 * │ └── uid.conf (Uid)
 * ├── cache/ (Cache)
 * │ └── junit.jar
 * └── data/ (Data)
 * ├── app/ (App)
 * │ └── {packageName}/
 * │  ├── base.apk
 * │  └── lib/
 * ├── user/ (User)
 * │ └── {userId}/
 * │  └── {packageName}/
 * │   ├── files/
 * │   ├── cache/
 * │   ├── lib/
 * │   └── databases/
 * └── user_de/ (UserDe)
 * └── {userId}/
 * └── {packageName}/
 * 
 * external_virtual/ (sExternalVirtualRoot)
 * └── storage/
 *  └── emulated/
 *   └── {userId}/
 *    └── Android/
 *     └── data/
 *      └── {packageName}/
 *       ├── files/
 *       └── cache/
 */

public class BEnvironmentX {

    private static File sVirtualRoot = new File(ProcessCore.getInstance().getContext().getCacheDir().getParent(), "virtual"); // /virtual

    /**
     * 外置存储上的虚拟树根，形如
     * {@code /storage/emulated/0/Android/data/<host>/files/virtual}。
     *
     * <p>用 {@code getExternalFilesDir("virtual")} 而不是手拼 "files/virtual"：它返回的
     * 正是 {@code .../files/virtual}，但会顺带处理多用户、外置存储被卸载、以及 ROM 把
     * 外置目录改到别的卷（{@code getExternalFilesDirs} 的第一项）等情况。手拼路径在
     * 这些机器上会指到一个不存在的卷。</p>
     *
     * <p>外置存储不可用（未挂载 / 用户关闭）时 {@code getExternalFilesDir()} 返回 null，
     * 旧代码会把这个 null 一路传下去，{@code FileUtils.mkdirs(null)} 直接 NPE，整个
     * 客户端初始化失败。这里退化成内置虚拟树下的 {@code external_virtual}，保证
     * 目录树始终存在，只是不再共享到外置存储。</p>
     */
    private static File sExternalVirtualRoot = resolveExternalVirtualRoot();

    private static File resolveExternalVirtualRoot() {
        File external = ProcessCore.getInstance().getContext().getExternalFilesDir("virtual");
        if (external != null) {
            return external;
        }
        return new File(sVirtualRoot, "external_virtual");
    }

    // 注意：framework 在 Android 12+ 只会把 sharedLibraryFiles 中以 .apk 结尾的路径
    // 加入 ClassLoader 的 dex path（见 LoadedApk#makePaths），因此这里虽然资源是
    // junit.jar，但落地文件名必须以 .apk 结尾，否则不会被加载。
    public static File JUNIT_JAR = new File(PrivateRoot.Cache.getDir(), "junit.apk");

    /**
     * 注入给虚拟应用的系统库缓存目录。
     * 这里存放从系统 /system/framework 等位置提取出来的 dex 库，
     * 统一以 .apk 结尾，保证在 Android 12+ 上会被 framework 当作代码路径加载。
     */
    public static class SystemLibrary {
        /** /virtual/system/lib/ */
        public static File getDir() {
            return new File(PrivateRoot.System.getDir(), "lib");
        }

        /** 系统库在缓存目录中的落地文件，例如 org.apache.http.legacy -> org.apache.http.legacy.apk */
        public static File getDexFile(String libraryName) {
            return new File(getDir(), libraryName + ".apk");
        }
    }

    public static void load() {
        FileUtils.mkdirs(sVirtualRoot);
        FileUtils.mkdirs(sExternalVirtualRoot);
        FileUtils.mkdirs(PrivateRoot.System.getDir());
        FileUtils.mkdirs(PrivateRoot.Cache.getDir());
        FileUtils.mkdirs(SystemLibrary.getDir());
    }

    /**
     * 补齐“真机上由系统在安装阶段预建、虚拟树里必须由我们自己创建”的目录。
     *
     * <p>目前只有 ART 的 profile 目录。系统中的 {@code ProfileSaver} / {@code ArtManager}
     * 只会往里 {@code open(O_CREAT)} / {@code rename}，从不 mkdir；父目录缺失时就会在
     * logcat 里反复报：
     * <pre>
     *   W .blackboxa64:p0: Failed to create temp profile file for
     *       /data/misc/profiles/cur/0/&lt;pkg&gt;/primary.prof: No such file or directory
     *   W .blackboxa64:p0: Could not save profiling info to ...
     * </pre>
     * 这些路径会被 native IO 重定向进虚拟树（见 io/redirect.cpp 对 /data/misc 的映射），
     * 所以在客户端建进程时按包补一遍即可。
     */
    public static void createSystemDirs(String packageName, int userId) {
        if (packageName == null || packageName.isEmpty()) {
            return;
        }
        FileUtils.mkdirs(PrivateRoot.Misc.Profiles.getCurDir(packageName, userId));
        FileUtils.mkdirs(PrivateRoot.Misc.Profiles.getRefDir(packageName));
    }

    public static File getVirtualRoot() {
        return sVirtualRoot;
    }

    public static File getExternalVirtualRoot() {
        return sExternalVirtualRoot;
    }
    /**
     * /data 下级目录
     */
    public static class PrivateRoot {
        public static class System {
            public static File getDir() {
                return new File(sVirtualRoot, "system");// - /virtual/system/
            }
            public static class Config {
                public static File getUserInfoConf() {
                    return new File(getDir(), "user.conf");// - /virtual/system/user.conf
                }

                public static File getUidConf() {
                    return new File(getDir(), "uid.conf");
                }

                public static File getPackageConf(String packageName) {
                    return new File(Data.App.getPackageDir(packageName), "package.conf");
                }

                public static File getFakeLocationConf() {
                    return new File(getDir(), "fake_location.conf");// - /virtual/system/fake_location.conf
                }
            }
        }
        public static class Cache {
            public static File getDir() {
                return new File(sVirtualRoot, "cache");// - /virtual/cache/
            }
        }
        public static class Data {
            public static class App {
                public static File getDir() {
                    return new File(sVirtualRoot, "data/app");
                }
                public static File getPackageDir(String packageName) {
                    return new File(getDir(), packageName);
                }
                public static class Apk {
                    public static File getBaseApk(String packageName) {
                        return new File(App.getPackageDir(packageName), "base.apk");  // ✅ 修复
                    }
                }
               public static class Lib {
                    public static File getDir(String packageName) {
                        return new File(App.getPackageDir(packageName), "lib");  // ✅ 修复
                    }
                }
            }
            public static class User {
                public static File getDir(int userId) {
                    return new File(sVirtualRoot, String.format(Locale.CHINA, "data/user/%d", userId));
                }
                public static File getPackageDir(String packageName, int userId) {
                    return new File(getDir(userId), packageName);
                }
                //下面的为(packageName)/
                public static class Files {
                    public static File getDir(String packageName, int userId) {
                        return new File(getPackageDir(packageName, userId), "files");
                    }
                }
                public static class Cache {
                    public static File getDir(String packageName, int userId) {
                        return new File(getPackageDir(packageName, userId), "cache");
                    }
                }
                public static class Lib {
                    public static File getDir(String packageName, int userId) {
                        return new File(getPackageDir(packageName, userId), "lib");
                    }
                }
                public static class Databases {
                    public static File getDir(String packageName, int userId) {
                        return new File(getPackageDir(packageName, userId), "databases");
                    }
                }
            }
            public static class UserDe {
                public static File getPackageDir(String packageName, int userId) {
                    return new File(sVirtualRoot,String.format(Locale.CHINA, "data/user_de/%d/%s", userId, packageName));
                }
            }
        }
        /**
         * /virtual/data/misc，对应真实系统的 /data/misc。
         */
        public static class Misc {
            public static class Profiles {
                /** /virtual/data/misc/profiles/cur/&lt;userId&gt;/&lt;packageName&gt;/ */
                public static File getCurDir(String packageName, int userId) {
                    return new File(sVirtualRoot, String.format(Locale.CHINA,
                            "data/misc/profiles/cur/%d/%s", userId, packageName));
                }
                /** /virtual/data/misc/profiles/ref/&lt;packageName&gt;/ */
                public static File getRefDir(String packageName) {
                    return new File(sVirtualRoot, String.format(Locale.CHINA,
                            "data/misc/profiles/ref/%s", packageName));
                }
            }
        }
    }

    /**
     * /storage 外部目录
     */
    public static class ExternalRoot {
        public static class Storage {
            public static File getEmulatedRoot(int userId) {
                return new File(sExternalVirtualRoot,
                        String.format(Locale.CHINA, "storage/emulated/%d/", userId));
            }
            public static class AndroidData {
                public static File getAppDir(String packageName, int userId) {
                    return new File(getEmulatedRoot(userId),
                            String.format(Locale.CHINA, "Android/data/%s", packageName));
                }
                public static class Files {
                    public static File getDir(String packageName, int userId) {
                        return new File(getAppDir(packageName, userId), "files");
                    }
                }
                public static class Cache {
                    public static File getDir(String packageName, int userId) {
                        return new File(getAppDir(packageName, userId), "cache");
                    }
                }
            }
        }
    }
}
// @formatter:on