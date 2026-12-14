package xin.micro.blackbox.client.hook;

import android.os.Build;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import mirror.android.app.ILocaleManager;
import xin.micro.blackbox.client.hook.binder.NativeBinderInterceptors;
import xin.micro.blackbox.client.hook.delegate.AppInstrumentation;
import xin.micro.blackbox.client.hook.proxies.accessibility.AccessibilityManagerStub;
import xin.micro.blackbox.client.hook.proxies.account.AccountManagerStub;
import xin.micro.blackbox.client.hook.proxies.am.ActivityManagerStub;
import xin.micro.blackbox.client.hook.proxies.am.ActivityTaskManagerStub;
import xin.micro.blackbox.client.hook.proxies.app.AlarmManagerStub;
import xin.micro.blackbox.client.hook.proxies.app.HCallbackStub;
import xin.micro.blackbox.client.hook.proxies.app.JobServiceStub;
import xin.micro.blackbox.client.hook.proxies.app.LocaleManagerStub;
import xin.micro.blackbox.client.hook.proxies.app.RoleManagerStub;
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
import xin.micro.blackbox.client.hook.proxies.os.UserManagerStub;
import xin.micro.blackbox.client.hook.proxies.os.storage.StorageManagerStub;
import xin.micro.blackbox.client.hook.proxies.permission.PermissionManagerStub;
import xin.micro.blackbox.client.hook.proxies.permission.UriGrantsManagerStub;
import xin.micro.blackbox.client.hook.proxies.persistent_data_block.PersistentDataBlockServiceStub;
import xin.micro.blackbox.client.hook.proxies.phonesubinfo.PhoneSubInfoStub;
import xin.micro.blackbox.client.hook.proxies.pm.LauncherAppsStub;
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
import xin.micro.blackbox.client.hook.proxies.vibrator.VibratorManagerStub;
import xin.micro.blackbox.client.hook.proxies.vibrator.VibratorStub;
import xin.micro.blackbox.client.hook.proxies.view.AutofillManagerStub;
import xin.micro.blackbox.client.hook.proxies.view.GraphicsStatsStub;
import xin.micro.blackbox.client.hook.proxies.vm.WindowManagerStub;
import xin.micro.blackbox.client.hook.proxies.wallpaper.WallpaperManagerStub;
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

    private static HookManager hookManager = new HookManager();

    private Map<Class<?>, IInjectHook> injectors = new HashMap<>();

    public static HookManager get() {
        return hookManager;
    }

    public void init() {
        if (ProcessCore.getInstance().isVirtualProcess()) {
            // native binder 拦截（取代 java.lang.reflect.Proxy 的那条路线）先装。
            //
            // 必须在任何 BinderInvocationStub 之前：装了之后，被登记的描述符在本进程的
            // IPCThreadState::transact 上就地完成，不再需要往 ServiceManager.sCache 里
            // 塞 proxy。放最前面也让「装不上」这件事在日志最开头就可见。
            NativeBinderInterceptors.install();

            addInjector(new DisplayManagerStub());
            addInjector(new OsStub());
            addInjector(new ActivityManagerStub());
            // PackageManager 不再有 Stub：整套 hook 已迁到 native binder 拦截，由本方法
            // 最开头的 NativeBinderInterceptors.install() 登记（见 proxies/pm/PackageManagerStub）。
            // 原来那套（LitePackageManagerStub / 更早的 PackageManagerStub）都要往
            // ActivityThread.sPackageManager / ContextImpl.mPackageManager /
            // ApplicationPackageManager#mPM 里写代理 —— 那是进程级替换，ApplicationPackageManager
            // 会被 JNI 直接调用，CheckJNI 会因 reflect.Proxy 的 dex cache 错位而 abort
            // （知识库 §3.3）。现在这些字段里装的是真实 IPackageManager，拦截发生在
            // IPCThreadState::transact，注入链整段消失。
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
            // 角色管理（默认浏览器 / 短信 / 桌面）：10+ 才有。之前完全没有代理，
            // 访客问「我是不是默认浏览器」时带着自己的包名落到真实服务，要么
            // SecurityException，要么恒 false。见 RoleManagerStub 的类注释。
            addInjector(new RoleManagerStub());
            // 壁纸服务：callingPackage 一族必须换成宿主包名，否则 Android 14+ 上
            // isWallpaperSupported / isSetWallpaperAllowed 恒 false、"设为壁纸"永久禁用。
            addInjector(new WallpaperManagerStub());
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
            } else {
                // S+ 的替代服务。之前这里什么都不加，等于 S+ 上访客完全没有人接管振动：
                // 系统按 (uid, opPkg) 查 OP_VIBRATE 时对不上，振动静默失效，部分 ROM 直接抛
                // SecurityException。见 VibratorManagerStub 的类注释。
                addInjector(new VibratorManagerStub());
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
            if (BuildCompat.isEmui()) {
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

            // 10.0（Q 起才有 activity_task 服务）。这里原来还多了一个独立的
            // `if (BuildCompat.isR()) addInjector(new ActivityTaskManagerStub());`：
            // 同一个 HashMap key 第二次 put 会覆盖第一次，等于每次注入都白构造一个
            // 多余的 Stub 对象，删掉即可，R+ 仍然走这条分支。
            if (BuildCompat.isQ()) {
                addInjector(new ActivityTaskManagerStub());
            }
            // 9.0
            if (BuildCompat.isPie()) {
            }
            // 8.0
            if (BuildCompat.isOreo()) {
                addInjector(new AutofillManagerStub());
                // device_identifiers 不再在这里注入：它已经迁到 native binder 拦截，
                // 由 NativeBinderInterceptors.install()（本方法最开头）统一登记，
                // 不再经过 java.lang.reflect.Proxy 与 ServiceManager.sCache。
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
            //
            // 这里原来又 addInjector(new JobServiceStub()) 一次：同一个 HashMap key 第二次
            // put 会把上面（:132，JobServiceStub 的正式注册点）那个实例覆盖掉，等于凭空多
            // 构造一个 Stub、并把它自己重新注入一次（JobServiceStub 会把代理写进
            // ActivityManagerService 相关单例，重复注入会套两层代理）。与 :217 那处被删掉的
            // ActivityTaskManagerStub 重复注册是同一类问题，一并删掉。

            // ---------------------------------------------------------------------------------
            // Process-wide compatibility fix that does not proxy a Binder object. The former
            // lsplant-based static-method hooks (Settings.Secure Android ID, FeatureFlagUtils,
            // Class.forName) were removed together with the lsplant dependency; only the
            // reflection-only permission-cache fix remains. Order relative to the Binder stubs is
            // irrelevant.
            // ---------------------------------------------------------------------------------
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
            if (BuildCompat.isMiui()) {
                addInjector(new MiuiSecurityStub());
            }
        }
        injectAll();
    }

    public void checkEnv(Class<?> clazz) {
        IInjectHook iInjectHook = injectors.get(clazz);
        if (iInjectHook != null && iInjectHook.isBadEnv()) {
            Log.d(TAG, "checkEnv: " + clazz.getSimpleName() + " is bad env");
            iInjectHook.injectHook();
        }
    }

    void addInjector(IInjectHook injectHook) {
        injectors.put(injectHook.getClass(), injectHook);
    }

    void injectAll() {
        for (IInjectHook value : injectors.values()) {
            try {
                // isBadEnv() 只用于打日志：环境不佳时也要注入一次，各 Stub 拿不到服务会在
                // getWho() 处安全退化（见 ClassInvocationStub#injectHook），不会中断整轮注入。
                value.injectHook();
                if (value.isBadEnv()) {
                    Log.e(TAG, "injectAll: " + value.getClass().getSimpleName() + " is bad env");
                }
            } catch (Throwable t) {
                // One broken stub must not prevent the remaining services from being hooked.
                Log.e(TAG, "injectHook failed: " + value.getClass().getSimpleName(), t);
            }
        }
    }
}
