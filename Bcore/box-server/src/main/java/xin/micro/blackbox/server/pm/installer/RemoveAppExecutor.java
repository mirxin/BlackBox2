package xin.micro.blackbox.server.pm.installer;

import xin.micro.blackbox.BEnvironmentX;
import xin.micro.blackbox.entity.pm.InstallOption;
import xin.micro.blackbox.utils.FileUtils;

import xin.micro.blackbox.entity.pm.BPackageSettings;
import xin.micro.blackbox.entity.pm.BPackageUserState;
import xin.micro.blackbox.entity.pm.BPackage;
/**
 * Created by Milk on 4/27/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class RemoveAppExecutor implements Executor {
    @Override
    public int exec(BPackageSettings ps, InstallOption option, int userId) {
        FileUtils.deleteDir(BEnvironmentX.PrivateRoot.Data.App.getPackageDir(ps.pkg.packageName));
        return 0;
    }
}
