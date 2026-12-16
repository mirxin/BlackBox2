package xin.micro.blackbox.server.pm.installer;

import xin.micro.blackbox.BEnvironmentX;
import xin.micro.blackbox.entity.pm.InstallOption;
import xin.micro.blackbox.entity.pm.BPackageSettings;
import xin.micro.blackbox.entity.pm.BPackageUserState;
import xin.micro.blackbox.entity.pm.BPackage;
import xin.micro.blackbox.utils.FileUtils;

/**
 * Created by Milk on 4/24/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 * 创建包相关的信息
 */
public class CreatePackageExecutor implements Executor {

    @Override
    public int exec(BPackageSettings ps, InstallOption option, int userId) {
        FileUtils.deleteDir(BEnvironmentX.PrivateRoot.Data.App.getPackageDir(ps.pkg.packageName));

        // create app dir
        FileUtils.mkdirs(BEnvironmentX.PrivateRoot.Data.App.getPackageDir(ps.pkg.packageName));
        FileUtils.mkdirs(BEnvironmentX.PrivateRoot.Data.App.Lib.getDir(ps.pkg.packageName));
        return 0;
    }
}
