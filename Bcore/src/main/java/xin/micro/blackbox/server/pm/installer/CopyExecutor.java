package xin.micro.blackbox.server.pm.installer;


import java.io.File;
import java.io.IOException;

// import xin.micro.blackbox.BEnvironment;
import xin.micro.blackbox.BEnvironmentX;
import xin.micro.blackbox.entity.pm.InstallOption;
import xin.micro.blackbox.server.pm.BPackageSettings;
import xin.micro.blackbox.utils.FileUtils;
import xin.micro.blackbox.utils.NativeUtils;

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
            File newFile = BEnvironmentX.PrivateRoot.Data.App.Apk.getBase(ps.pkg.packageName);
            try {
                if (option.isFlag(InstallOption.FLAG_URI_FILE)) {
                    boolean b = FileUtils.renameTo(origFile, newFile);
                    if (!b) {
                        FileUtils.copyFile(origFile, newFile);
                    }
                } else {
                    FileUtils.copyFile(origFile, newFile);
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
        return 0;
    }
}
