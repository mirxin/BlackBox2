package xin.micro.blackbox.server.pm;

import android.os.RemoteException;

import java.util.ArrayList;
import java.util.List;

import xin.micro.blackbox.entity.pm.InstallOption;
import xin.micro.blackbox.server.ISystemService;
import xin.micro.blackbox.server.pm.installer.CopyExecutor;
import xin.micro.blackbox.server.pm.installer.CreatePackageExecutor;
import xin.micro.blackbox.server.pm.installer.CreateUserExecutor;
import xin.micro.blackbox.server.pm.installer.Executor;
import xin.micro.blackbox.server.pm.installer.RemoveAppExecutor;
import xin.micro.blackbox.server.pm.installer.RemoveUserExecutor;
import xin.micro.blackbox.utils.Slog;

import xin.micro.blackbox.entity.pm.BPackageSettings;
import xin.micro.blackbox.entity.pm.BPackageUserState;
import xin.micro.blackbox.entity.pm.BPackage;
/**
 * Created by Milk on 4/21/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class BPackageInstallerService extends IBPackageInstallerService.Stub implements ISystemService {
    public static final String TAG = "BPackageInstallerService";

    private static final BPackageInstallerService service = new BPackageInstallerService();

    public static BPackageInstallerService get() {
        return service;
    }

    @Override
    public int installPackageAsUser(BPackageSettings ps, int userId) throws RemoteException {
        List<Executor> executors = new ArrayList<>();
        // 创建用户环境相关操作
        executors.add(new CreateUserExecutor());
        // 创建应用环境相关操作
        executors.add(new CreatePackageExecutor());
        // 拷贝应用相关文件
        executors.add(new CopyExecutor());
        return runExecutors("installPackageAsUser", executors, ps, userId);
    }

    @Override
    public int uninstallPackageAsUser(BPackageSettings ps, boolean removeApp, int userId) {
        List<Executor> executors = new ArrayList<>();
        if (removeApp) {
            // 移除App
            executors.add(new RemoveAppExecutor());
        }
        // 移除用户相关目录
        executors.add(new RemoveUserExecutor());
        return runExecutors("uninstallPackageAsUser", executors, ps, userId);
    }

    @Override
    public int updatePackage(BPackageSettings ps) {
        List<Executor> executors = new ArrayList<>();
        executors.add(new CreatePackageExecutor());
        executors.add(new CopyExecutor());
        return runExecutors("updatePackage", executors, ps, -1);
    }

    @Override
    public void systemReady() {

    }

    /**
     * 安装/卸载/更新都是"按顺序执行一串 Executor，遇到非 0 返回值立即中断"，
     * 之前三个方法各写了一遍同样的循环，这里统一。
     */
    private static int runExecutors(String action, List<Executor> executors, BPackageSettings ps, int userId) {
        InstallOption option = ps.installOption;
        for (Executor executor : executors) {
            int exec = executor.exec(ps, option, userId);
            Slog.d(TAG, action + ": " + executor.getClass().getSimpleName() + " exec: " + exec);
            if (exec != 0) {
                return exec;
            }
        }
        return 0;
    }
}
