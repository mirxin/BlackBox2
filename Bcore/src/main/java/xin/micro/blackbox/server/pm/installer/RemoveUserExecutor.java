package xin.micro.blackbox.server.pm.installer;

import xin.micro.blackbox.BEnvironmentX;
import xin.micro.blackbox.entity.pm.InstallOption;
import xin.micro.blackbox.utils.FileUtils;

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
 * 创建用户相关
 */
public class RemoveUserExecutor implements Executor {

    @Override
    public int exec(BPackageSettings ps, InstallOption option, int userId) {
        String packageName = ps.pkg.packageName;
        // delete user dir
        FileUtils.deleteDir(BEnvironmentX.PrivateRoot.Data.User.getPackageDir(packageName, userId));
        FileUtils.deleteDir(BEnvironmentX.PrivateRoot.Data.UserDe.getPackageDir(packageName, userId));
        return 0;
    }
}
