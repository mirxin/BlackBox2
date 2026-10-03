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

    private static File sVirtualRoot = new File(ProcessCore.getInstance().getContext().getCacheDir().getParent(),
            "virtual");

    private static File sExternalVirtualRoot = ProcessCore.getInstance().getContext().getExternalFilesDir("virtual");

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