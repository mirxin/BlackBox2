package xin.micro.blackbox.server;

import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;

import java.util.List;
import java.util.ArrayList;
import java.util.concurrent.atomic.AtomicBoolean;

// import xin.micro.blackbox.BEnvironment;
import xin.micro.blackbox.BEnvironmentX;
import xin.micro.blackbox.BlackBoxCore;
import xin.micro.blackbox.client.hook.env.ClientSystemEnv;
import xin.micro.blackbox.entity.pm.InstallOption;
import xin.micro.blackbox.entity.pm.InstallResult;
import xin.micro.blackbox.server.am.BActivityManagerService;
import xin.micro.blackbox.server.am.BJobManagerService;
import xin.micro.blackbox.server.os.BStorageManagerService;
import xin.micro.blackbox.server.pm.BPackageInstallerService;
import xin.micro.blackbox.server.pm.BPackageManagerService;
import xin.micro.blackbox.server.user.BUserHandle;
import xin.micro.blackbox.server.user.BUserManagerService;
import xin.micro.blackbox.server.notification.BNotificationManagerService;

/**
 * Created by Milk on 4/22/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶 つ０
 * しーＪ
 * 此处无Bug
 */
public class BlackBoxSystem {
    private static BlackBoxSystem sBlackBoxSystem;
    private final List<ISystemService> mServices = new ArrayList<>();
    private final static AtomicBoolean isStartup = new AtomicBoolean(false);

    public static BlackBoxSystem getSystem() {
        if (sBlackBoxSystem == null) {
            synchronized (BlackBoxSystem.class) {
                if (sBlackBoxSystem == null) {
                    sBlackBoxSystem = new BlackBoxSystem();
                }
            }
        }
        return sBlackBoxSystem;
    }

    public void startup() {
        if (isStartup.getAndSet(true)) {
            return;
        }
        // BEnvironment.load();
        BEnvironmentX.load();
        
        mServices.add(BPackageManagerService.get());
        mServices.add(BUserManagerService.get());
        mServices.add(BActivityManagerService.get());
        mServices.add(BJobManagerService.get());
        mServices.add(BStorageManagerService.get());
        mServices.add(BPackageInstallerService.get());
        // mServices.add(BProcessManager.get());
        mServices.add(BNotificationManagerService.get());

        for (ISystemService service : mServices) {
            service.systemReady();
        }

        List<String> preInstallPackages = ClientSystemEnv.getPreInstallPackages();
        for (String preInstallPackage : preInstallPackages) {
            try {
                PackageInfo packageInfo = BlackBoxCore.getPackageManager().getPackageInfo(preInstallPackage, 0);
                BPackageManagerService.get().installPackageAsUser(packageInfo.applicationInfo.sourceDir,
                        InstallOption.installBySystem(), BUserHandle.USER_ALL);
            } catch (PackageManager.NameNotFoundException ignored) {
            }
        }
    }
}
