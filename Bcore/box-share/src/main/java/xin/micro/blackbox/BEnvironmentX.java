package xin.micro.blackbox;

// @formatter:off

import java.io.File;
import java.util.Locale;

import xin.micro.blackbox.utils.FileUtils;
import xin.micro.blackbox.share.process.ProcessCore;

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

    //?????
    public static File JUNIT_JAR = new File(PrivateRoot.Cache.getDir(), "junit.jar");

    public static void load() {
        FileUtils.mkdirs(sVirtualRoot);
        FileUtils.mkdirs(sExternalVirtualRoot);
        FileUtils.mkdirs(PrivateRoot.System.getDir());
        FileUtils.mkdirs(PrivateRoot.Cache.getDir());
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