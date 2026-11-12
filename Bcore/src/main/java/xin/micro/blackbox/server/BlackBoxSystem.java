package xin.micro.blackbox.server;

import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;

import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.atomic.AtomicBoolean;

import xin.micro.blackbox.BEnvironmentX;
import xin.micro.blackbox.BlackBoxCore;
import xin.micro.blackbox.client.hook.env.ClientSystemEnv;
import xin.micro.blackbox.entity.pm.InstallOption;
import xin.micro.blackbox.server.am.BActivityManagerService;
import xin.micro.blackbox.server.am.BJobManagerService;
import xin.micro.blackbox.server.location.BLocationManagerService;
import xin.micro.blackbox.server.link.BLinkManagerService;
import xin.micro.blackbox.server.notification.BNotificationManagerService;
import xin.micro.blackbox.server.os.BStorageManagerService;
import xin.micro.blackbox.server.pm.BPackageInstallerService;
import xin.micro.blackbox.server.pm.BPackageManagerService;
import xin.micro.blackbox.server.user.BUserHandle;
import xin.micro.blackbox.server.user.BUserManagerService;

/**
 * Created by Milk on 4/22/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶 つ０
 * しーＪ
 * 此处无Bug
 */
public final class BlackBoxSystem {
    private static volatile BlackBoxSystem sBlackBoxSystem;
    private static final AtomicBoolean isStartup = new AtomicBoolean(false);

    public static BlackBoxSystem getSystem() {
        BlackBoxSystem system = sBlackBoxSystem;
        if (system == null) {
            synchronized (BlackBoxSystem.class) {
                system = sBlackBoxSystem;
                if (system == null) {
                    system = new BlackBoxSystem();
                    sBlackBoxSystem = system;
                }
            }
        }
        return system;
    }

    private BlackBoxSystem() {
    }

    public void startup() {
        if (isStartup.getAndSet(true)) {
            return;
        }
        BEnvironmentX.load();

        List<ISystemService> services = new ArrayList<>();
        services.add(BPackageManagerService.get());
        services.add(BUserManagerService.get());
        services.add(BActivityManagerService.get());
        services.add(BJobManagerService.get());
        services.add(BStorageManagerService.get());
        services.add(BPackageInstallerService.get());
        services.add(BNotificationManagerService.get());
        services.add(BLocationManagerService.get());
        // native link 注册表：app 主进程通过它查看/结束已注册的虚拟进程。
        services.add(BLinkManagerService.get());

        for (ISystemService service : services) {
            service.systemReady();
        }

        // PM 必须最先就绪：下面的预装包依赖 BPackageManagerService 已经能解析 APK。
        installPreInstalledPackages();
    }

    private void installPreInstalledPackages() {
        for (String preInstallPackage : ClientSystemEnv.getPreInstallPackages()) {
            try {
                PackageInfo packageInfo = BlackBoxCore.getPackageManager().getPackageInfo(preInstallPackage, 0);
                if (packageInfo == null || packageInfo.applicationInfo == null) {
                    continue;
                }
                BPackageManagerService.get().installPackageAsUser(packageInfo.applicationInfo.sourceDir,
                        InstallOption.installBySystem(), BUserHandle.USER_ALL);
            } catch (PackageManager.NameNotFoundException ignored) {
            }
        }
    }
}
