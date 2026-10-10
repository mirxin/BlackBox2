package xin.micro.blackbox.client.hook;

import android.os.Build;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import mirror.android.app.ILocaleManager;
import xin.micro.blackbox.client.hook.delegate.AppInstrumentation;
import xin.micro.blackbox.client.hook.proxies.accessibility.AccessibilityManagerStub;
import xin.micro.blackbox.client.hook.proxies.account.AccountManagerStub;
import xin.micro.blackbox.client.hook.proxies.am.ActivityManagerStub;
import xin.micro.blackbox.client.hook.proxies.am.ActivityTaskManagerStub;
import xin.micro.blackbox.client.hook.proxies.app.AlarmManagerStub;
import xin.micro.blackbox.client.hook.proxies.app.HCallbackStub;
import xin.micro.blackbox.client.hook.proxies.app.JobServiceStub;
import xin.micro.blackbox.client.hook.proxies.app.LocaleManagerStub;
import xin.micro.blackbox.client.hook.proxies.appops.FlymePermissionServiceStub;
import xin.micro.blackbox.client.hook.proxies.appops.SmtOpsManagerStub;
import xin.micro.blackbox.client.hook.proxies.appos.AppOpsManagerStub;
import xin.micro.blackbox.client.hook.proxies.appwidget.AppWidgetManagerStub;
import xin.micro.blackbox.client.hook.proxies.audio.AudioManagerStub;
import xin.micro.blackbox.client.hook.proxies.backup.BackupManagerStub;
import xin.micro.blackbox.client.hook.proxies.battery_stats.BatteryStatsHub;
import xin.micro.blackbox.client.hook.proxies.bluetooth.BluetoothStub;
import xin.micro.blackbox.client.hook.proxies.clipboard.ClipBoardStub;
import xin.micro.blackbox.client.hook.proxies.context.ContentServiceStub;
import xin.micro.blackbox.client.hook.proxies.context.RestrictionsManagerStub;
import xin.micro.blackbox.client.hook.proxies.context_hub.ContextHubServiceStub;
import xin.micro.blackbox.client.hook.proxies.devicepolicy.DevicePolicyManagerStub;
import xin.micro.blackbox.client.hook.proxies.display.DisplayManagerStub;
import xin.micro.blackbox.client.hook.proxies.dropbox.DropBoxManagerStub;
import xin.micro.blackbox.client.hook.proxies.fingerprint.FingerprintManagerStub;
import xin.micro.blackbox.client.hook.proxies.gms.GmsServiceStub;
import xin.micro.blackbox.client.hook.proxies.global.AndroidIdStub;
import xin.micro.blackbox.client.hook.proxies.global.ClassLoaderStub;
import xin.micro.blackbox.client.hook.proxies.global.FeatureFlagUtilsStub;
import xin.micro.blackbox.client.hook.proxies.global.PermissionCacheCompat;
import xin.micro.blackbox.client.hook.proxies.hardware.SensorPrivacyStub;
import xin.micro.blackbox.client.hook.proxies.miui.MiuiSecurityStub;
import xin.micro.blackbox.client.hook.proxies.view.SensitiveContentProtectionStub;
import xin.micro.blackbox.client.hook.proxies.imms.MmsStub;
import xin.micro.blackbox.client.hook.proxies.input.InputMethodManagerStub;
import xin.micro.blackbox.client.hook.proxies.isms.ISmsStub;
import xin.micro.blackbox.client.hook.proxies.isub.ISubStub;
import xin.micro.blackbox.client.hook.proxies.libcore.OsStub;
import xin.micro.blackbox.client.hook.proxies.location.LocationManagerStub;
import xin.micro.blackbox.client.hook.proxies.media.router.MediaRouterServiceStub;
import xin.micro.blackbox.client.hook.proxies.net.ConnectivityManagerStub;
import xin.micro.blackbox.client.hook.proxies.network.NetworkManagementStub;
import xin.micro.blackbox.client.hook.proxies.notification.NotificationManagerStub;
import xin.micro.blackbox.client.hook.proxies.os.DeviceIdentifiersPolicyStub;
import xin.micro.blackbox.client.hook.proxies.os.UserManagerStub;
import xin.micro.blackbox.client.hook.proxies.os.storage.StorageManagerStub;
import xin.micro.blackbox.client.hook.proxies.permission.PermissionManagerStub;
import xin.micro.blackbox.client.hook.proxies.permission.UriGrantsManagerStub;
import xin.micro.blackbox.client.hook.proxies.persistent_data_block.PersistentDataBlockServiceStub;
import xin.micro.blackbox.client.hook.proxies.phonesubinfo.PhoneSubInfoStub;
import xin.micro.blackbox.client.hook.proxies.pm.LauncherAppsStub;
import xin.micro.blackbox.client.hook.proxies.pm.LitePackageManagerStub;
import xin.micro.blackbox.client.hook.proxies.pm.ShortcutManagerStub;
import xin.micro.blackbox.client.hook.proxies.power.PowerManagerStub;
import xin.micro.blackbox.client.hook.proxies.search.SearchManagerStub;
import xin.micro.blackbox.client.hook.proxies.session.MediaSessionManagerStub;
import xin.micro.blackbox.client.hook.proxies.storage_stats.StorageStatsStub;
import xin.micro.blackbox.client.hook.proxies.system.LockSettingsStub;
import xin.micro.blackbox.client.hook.proxies.system.SystemUpdateStub;
import xin.micro.blackbox.client.hook.proxies.system.WifiScannerStub;
import xin.micro.blackbox.client.hook.proxies.telecom.TelecomManagerStub;
import xin.micro.blackbox.client.hook.proxies.telephony.HwTelephonyStub;
import xin.micro.blackbox.client.hook.proxies.telephony.TelephonyManagerStub;
import xin.micro.blackbox.client.hook.proxies.telephony.TelephonyRegistryStub;
import xin.micro.blackbox.client.hook.proxies.usage.UsageStatsManagerStub;
import xin.micro.blackbox.client.hook.proxies.vibrator.VibratorStub;
import xin.micro.blackbox.client.hook.proxies.view.AutofillManagerStub;
import xin.micro.blackbox.client.hook.proxies.view.GraphicsStatsStub;
import xin.micro.blackbox.client.hook.proxies.vm.WindowManagerStub;
import xin.micro.blackbox.client.hook.proxies.wifi.WifiManagerStub;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.compat.BuildCompat;

/**
 * Created by Milk on 3/30/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶 つ０
 * しーＪ
 * 此处无Bug
 */
public class HookManager {
    public static final String TAG = "HookManager";

    private static HookManager sHookManager = new HookManager();

    private Map<Class<?>, IInjectHook> mInjectors = new HashMap<>();

    public static HookManager get() {
        return sHookManager;
    }

    public void init() {
        if (ProcessCore.getInstance().isVirtualProcess()) {
            addInjector(new DisplayManagerStub());
            addInjector(new OsStub());
            addInjector(new ActivityManagerStub());
            // addInjector(new PackageManagerStub());
            addInjector(new LitePackageManagerStub());
            addInjector(new SearchManagerStub());
            addInjector(new TelephonyManagerStub());
            addInjector(new TelephonyRegistryStub()); // 新增：代理 telephony.registry
            addInjector(new HCallbackStub());
            addInjector(new AppOpsManagerStub());
            addInjector(new AccountManagerStub());

            // Samsung SMT app-ops service (present only on some Samsung ROMs)
            if (mirror.com.android.internal.app.ISmtOpsService.TYPE != null) {
                addInjector(new SmtOpsManagerStub());
            }
            // Meizu Flyme permission service
            if (mirror.oem.IFlymePermissionService.TYPE != null) {
                addInjector(new FlymePermissionServiceStub());
            }
            addInjector(new NotificationManagerStub());
            addInjector(new AlarmManagerStub());
            addInjector(new AppWidgetManagerStub());
            addInjector(new ContentServiceStub());
            addInjector(new WindowManagerStub());
            addInjector(new UserManagerStub());
            addInjector(new RestrictionsManagerStub());
            addInjector(new MediaSessionManagerStub());
            addInjector(new LocationManagerStub());
            addInjector(new StorageManagerStub());
            addInjector(new LauncherAppsStub());
            addInjector(new JobServiceStub());
            addInjector(new AccessibilityManagerStub());
            addInjector(new ConnectivityManagerStub());
            addInjector(new ClipBoardStub());
            addInjector(new PowerManagerStub());
            addInjector(new DropBoxManagerStub());
            addInjector(new NetworkManagementStub());

            if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) {
                // 该类自 Android 12 (API 31) 起被 VibratorManagerService 取代，不再存在。
                addInjector(new VibratorStub());
            }

            // 5.0+
            if (BuildCompat.isL()) {
                addInjector(new UsageStatsManagerStub());
                addInjector(new PersistentDataBlockServiceStub());
            }
            // 8.0+
            if (BuildCompat.isOreo()) {
                addInjector(new StorageStatsStub());
            }

            // Telephony / device identity cluster (VirtualBox port)
            addInjector(new ISmsStub());
            addInjector(new PhoneSubInfoStub());
            addInjector(new InputMethodManagerStub());
            // 5.0+
            if (BuildCompat.isL()) {
                addInjector(new ISubStub());
                addInjector(new MmsStub());
                addInjector(new TelecomManagerStub());
            }
            // 6.0+
            if (BuildCompat.isM()) {
                addInjector(new FingerprintManagerStub());
            }

            // Huawei-only telephony service
            if (BuildCompat.isEMUI()) {
                addInjector(new HwTelephonyStub());
            }

            // Audio / policy / backup cluster (VirtualBox port)
            addInjector(new AudioManagerStub());
            addInjector(new DevicePolicyManagerStub());
            addInjector(new BackupManagerStub());
            // 7.0+
            if (BuildCompat.isN()) {
                addInjector(new BatteryStatsHub());
            }
            // 8.0+
            if (BuildCompat.isOreo()) {
                addInjector(new ContextHubServiceStub());
            }

            // System fallbacks for ROMs that lack these services (VirtualBox port)
            if (BuildCompat.isN()) {
                addInjector(new WifiScannerStub());
            }
            if (BuildCompat.isPie()) {
                addInjector(new SystemUpdateStub());
                addInjector(new LockSettingsStub());
            }

            // Permission isolation (VirtualBox port)
            addInjector(new UriGrantsManagerStub());
            addInjector(new WifiManagerStub());
            addInjector(new BluetoothStub());
            addInjector(new MediaRouterServiceStub());
            // 11.0+
            if (BuildCompat.isR()) {
                addInjector(new PermissionManagerStub());
            }

            // 13.0 per-app locale (LocaleManager)，否则 vapp 在 <clinit> 里
            // 调 setApplicationLocales 会因 uid/包名不匹配抛 SecurityException。
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU
                    && ILocaleManager.TYPE != null) {
                addInjector(new LocaleManagerStub());
            }

            addInjector(AppInstrumentation.get());

            // 11.0
            if (BuildCompat.isR()) {
                addInjector(new ActivityTaskManagerStub());
            }
            // 10.0
            if (BuildCompat.isQ()) {
                addInjector(new ActivityTaskManagerStub());
            }
            // 9.0
            if (BuildCompat.isPie()) {
            }
            // 8.0
            if (BuildCompat.isOreo()) {
                addInjector(new AutofillManagerStub());
                addInjector(new DeviceIdentifiersPolicyStub());
            }
            // 7.1
            if (BuildCompat.isN_MR1()) {
                addInjector(new ShortcutManagerStub());
            }
            // 7.0
            if (BuildCompat.isN()) {
            }
            // 6.0
            if (BuildCompat.isM()) {
                addInjector(new GraphicsStatsStub());
            }
            // 5.0
            if (BuildCompat.isL()) {
                addInjector(new JobServiceStub());
            }

            // ---------------------------------------------------------------------------------
            // Global (static-method) hooks ported from the upstream snapshot. These do not proxy an
            // object; they install lsplant hooks on framework static methods (Settings.Secure,
            // FeatureFlagUtils, Class.forName). Order relative to the Binder stubs is irrelevant.
            // ---------------------------------------------------------------------------------
            addInjector(new AndroidIdStub());
            addInjector(new FeatureFlagUtilsStub());
            addInjector(new ClassLoaderStub());
            addInjector(new PermissionCacheCompat());

            // Google Play services broker (skipped when GMS classes / the service are unavailable).
            addInjector(new GmsServiceStub());

            // 12.0 sensor-privacy toggle (must never mask the guest's own mic/camera permission).
            if (BuildCompat.isS()) {
                addInjector(new SensorPrivacyStub());
            }
            // 14.0 sensitive-content protection service.
            if (Build.VERSION.SDK_INT >= 34) {
                addInjector(new SensitiveContentProtectionStub());
            }
            // Xiaomi MIUI/HyperOS vendor security service (skipped when absent).
            if (BuildCompat.isMIUI()) {
                addInjector(new MiuiSecurityStub());
            }
        }
        injectAll();
    }

    public void checkEnv(Class<?> clazz) {
        IInjectHook iInjectHook = mInjectors.get(clazz);
        if (iInjectHook != null && iInjectHook.isBadEnv()) {
            Log.d(TAG, "checkEnv: " + clazz.getSimpleName() + " is bad env");
            iInjectHook.injectHook();
        }
    }

    void addInjector(IInjectHook injectHook) {
        mInjectors.put(injectHook.getClass(), injectHook);
    }

    void injectAll() {
        for (IInjectHook value : mInjectors.values()) {
            try {
                if (!value.isBadEnv()) {
                    value.injectHook();
                } else {
                    value.injectHook();
                    Log.e(TAG, "checkEnv: " + value.getClass().getSimpleName() + " is bad env");
                }
            } catch (Throwable t) {
                // One broken stub must not prevent the remaining services from being hooked.
                Log.e(TAG, "injectHook failed: " + value.getClass().getSimpleName(), t);
            }
        }
    }
}
