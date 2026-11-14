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
public class CreateUserExecutor implements Executor {

    @Override
    public int exec(BPackageSettings ps, InstallOption option, int userId) {
        String packageName = ps.pkg.packageName;
        FileUtils.deleteDir(BEnvironmentX.PrivateRoot.Data.User.Lib.getDir(packageName, userId));

        // create user dir
        FileUtils.mkdirs(BEnvironmentX.PrivateRoot.Data.User.getPackageDir(packageName, userId));
        FileUtils.mkdirs(BEnvironmentX.PrivateRoot.Data.User.Cache.getDir(packageName, userId));
        FileUtils.mkdirs(BEnvironmentX.PrivateRoot.Data.User.Files.getDir(packageName, userId));
        FileUtils.mkdirs(BEnvironmentX.PrivateRoot.Data.User.Databases.getDir(packageName, userId));
        FileUtils.mkdirs(BEnvironmentX.PrivateRoot.Data.UserDe.getPackageDir(packageName, userId));

//        try {
//            // /data/data/xx/lib -> /data/app/xx/lib
//            FileUtils.createSymlink(BEnvironment.getAppLibDir(ps.pkg.packageName).getAbsolutePath(), BEnvironment.getDataLibDir(packageName, userId).getAbsolutePath());
//        } catch (Exception e) {
//            e.printStackTrace();
//            return -1;
//        }
        return 0;
    }
}
