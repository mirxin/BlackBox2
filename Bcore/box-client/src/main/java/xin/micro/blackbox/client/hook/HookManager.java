package xin.micro.blackbox.client.hook;

import android.os.Build;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import mirror.android.app.ILocaleManager;
import xin.micro.blackbox.client.hook.proxies.accessibility.AccessibilityManagerStub;
import xin.micro.blackbox.client.hook.proxies.am.ActivityManagerStub;
import xin.micro.blackbox.client.hook.proxies.am.ActivityTaskManagerStub;
import xin.micro.blackbox.client.hook.proxies.app.AlarmManagerStub;
import xin.micro.blackbox.client.hook.proxies.app.HCallbackStub;
import xin.micro.blackbox.client.hook.proxies.app.JobServiceStub;
import xin.micro.blackbox.client.hook.proxies.app.LocaleManagerStub;
import xin.micro.blackbox.client.hook.proxies.notification.NotificationManagerStub;
import xin.micro.blackbox.client.hook.proxies.appos.AppOpsManagerStub;
import xin.micro.blackbox.client.hook.proxies.context.ContentServiceStub;
import xin.micro.blackbox.client.hook.proxies.context.RestrictionsManagerStub;
import xin.micro.blackbox.client.hook.proxies.display.DisplayManagerStub;
import xin.micro.blackbox.client.hook.proxies.os.DeviceIdentifiersPolicyStub;
import xin.micro.blackbox.client.hook.proxies.os.UserManagerStub;
import xin.micro.blackbox.client.hook.proxies.os.storage.StorageManagerStub;
import xin.micro.blackbox.client.hook.proxies.pm.LauncherAppsStub;
import xin.micro.blackbox.client.hook.proxies.pm.PackageManagerStub;
import xin.micro.blackbox.client.hook.proxies.pm.LitePackageManagerStub;
import xin.micro.blackbox.client.hook.proxies.pm.ShortcutManagerStub;
import xin.micro.blackbox.client.hook.proxies.net.ConnectivityManagerStub;
import xin.micro.blackbox.client.hook.proxies.view.AutofillManagerStub;
import xin.micro.blackbox.client.hook.proxies.view.GraphicsStatsStub;
import xin.micro.blackbox.client.hook.proxies.vm.WindowManagerStub;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.client.hook.delegate.AppInstrumentation;
import xin.micro.blackbox.client.hook.proxies.appwidget.AppWidgetManagerStub;
import xin.micro.blackbox.client.hook.proxies.libcore.OsStub;
import xin.micro.blackbox.client.hook.proxies.location.LocationManagerStub;
import xin.micro.blackbox.client.hook.proxies.session.MediaSessionManagerStub;
import xin.micro.blackbox.client.hook.proxies.telephony.TelephonyManagerStub;
import xin.micro.blackbox.client.hook.proxies.telephony.TelephonyRegistryStub;
import xin.micro.blackbox.utils.compat.BuildCompat;

/**
 * Created by Milk on 3/30/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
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
            addInjector(new TelephonyManagerStub());
            addInjector(new TelephonyRegistryStub());   // 新增：代理 telephony.registry
            addInjector(new HCallbackStub());
            addInjector(new AppOpsManagerStub());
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
            value.injectHook();
        }
    }
}
