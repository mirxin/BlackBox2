package xin.micro.blackbox.server.pm.installer;


import java.io.File;
import java.io.IOException;

import xin.micro.blackbox.BEnvironmentX;
import xin.micro.blackbox.entity.pm.InstallOption;
import xin.micro.blackbox.server.pm.SplitApkCompat;
import xin.micro.blackbox.utils.FileUtils;
import xin.micro.blackbox.utils.NativeUtils;

import xin.micro.blackbox.entity.pm.BPackageSettings;
import xin.micro.blackbox.entity.pm.BPackageUserState;
import xin.micro.blackbox.entity.pm.BPackage;
/**
 * Created by Milk on 4/24/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 * 拷贝文件相关
 */
public class CopyExecutor implements Executor {

    @Override
    public int exec(BPackageSettings ps, InstallOption option, int userId) {
        try {
            NativeUtils.copyNativeLib(new File(ps.pkg.baseCodePath), BEnvironmentX.PrivateRoot.Data.App.Lib.getDir(ps.pkg.packageName));
        } catch (Exception e) {
            e.printStackTrace();
            return -1;
        }
        if (option.isFlag(InstallOption.FLAG_STORAGE)) {
            // 外部安装
            File origFile = new File(ps.pkg.baseCodePath);
            File newFile = BEnvironmentX.PrivateRoot.Data.App.Apk.getBaseApk(ps.pkg.packageName);
            try {
                if (option.isFlag(InstallOption.FLAG_URI_FILE)) {
                    boolean b = FileUtils.renameTo(origFile, newFile);
                    if (!b) {
                        FileUtils.copyFile(origFile, newFile);
                    }
                } else {
                    FileUtils.copyFile(origFile, newFile);
                }
                // 兜底校验：拷贝/改名后长度必须与原 APK 一致，否则说明拷贝被截断
                // （历史上 FileChannel.write() 未循环写会导致这种静默损坏），
                // 直接判安装失败，避免把一个坏掉的 base.apk 留给访客——
                // 那会在运行时表现为 Unity/zip 解压报
                // "Inflate Error: invalid code lengths set"。
                if (newFile.length() != origFile.length()) {
                    newFile.delete();
                    return -1;
                }
                try {
                    int mode = FileUtils.FileMode.MODE_IRUSR
                            | FileUtils.FileMode.MODE_IRGRP
                            | FileUtils.FileMode.MODE_IROTH;
                    FileUtils.chmod(newFile.getAbsolutePath(), mode);
                } catch (Exception chmodException) {
                    chmodException.printStackTrace();
                }
                // update baseCodePath
                ps.pkg.baseCodePath = newFile.getAbsolutePath();
            } catch (IOException e) {
                e.printStackTrace();
                return -1;
            }
        } else if (option.isFlag(InstallOption.FLAG_SYSTEM)) {
            // 系统安装
        }
        // App Bundle（split APK）应用的 .so 只在 split_config.<abi>.apk 里，base.apk 里
        // 一个都没有；不从这里补一份，访客进程 System.loadLibrary 会报 UnsatisfiedLinkError。
        for (String splitCodePath : SplitApkCompat.resolve(ps.pkg, ps.pkg.baseCodePath)) {
            try {
                NativeUtils.copyNativeLib(new File(splitCodePath),
                        BEnvironmentX.PrivateRoot.Data.App.Lib.getDir(ps.pkg.packageName));
            } catch (Exception e) {
                // split 里的 .so 抽不出来不应该让整个安装失败，纯 Java 的应用照常能跑。
                e.printStackTrace();
            }
        }
        return 0;
    }
}
