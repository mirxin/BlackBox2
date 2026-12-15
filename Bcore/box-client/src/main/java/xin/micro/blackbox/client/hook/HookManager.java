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
 *
 * <h3>本类的形态在「全量迁到 native binder 拦截」之后变了</h3>
 *
 * <p>以前这里是一长串 {@code addInjector(new XxxStub())}：每个 Stub 都是
 * {@code BinderInvocationStub} / {@code ClassInvocationStub}，构造时 {@code getWho()} 取真实服务、
 * 造一个 {@code java.lang.reflect.Proxy}、再写回系统单例或 {@code ServiceManager.sCache}。
 * 那条路线有 {@code AGENTS_MEMORY} §3.3 记的硬伤：reflect.Proxy 对象一旦流到 JNI（native 库、
 * 厂商 so、framework 的 JNI 都会），ART 的 CheckJNI 取 shorty 时会索引到别的 dex 上并 abort。</p>
 *
 * <p>现在拦截发生在更下面一层：{@code libbinder} 的 {@code IPCThreadState::transact} 被 inline
 * hook（见 {@link NativeBinderInterceptors} 与 {@code jni/binder/}），命中登记描述符的事务在
 * <b>进驱动之前</b>就地完成并返回 {@code NO_ERROR}。整条链路上没有 proxy 对象，也没有任何系统
 * 单例/缓存被替换，所以：</p>
 *
 * <ul>
 *   <li>{@code proxies/} 下所有服务 Stub 都改成 {@code public static void register()}，由
 *       {@link NativeBinderInterceptors#install()} 统一登记，<b>不再进 {@link #injectors}</b>；</li>
 *   <li>{@link #injectors} 只剩<b>不做 Binder 代理</b>的那几个注入器（{@link HCallbackStub}
 *       的 Handler 回调、{@link AppInstrumentation} 的 Instrumentation、{@link PermissionCacheCompat}
 *       的反射式权限缓存修正）；</li>
 *   <li>{@code LockSettingsStub} / {@code SystemUpdateStub} / {@code WifiScannerStub} 是
 *       「服务不存在时往 {@code sCache} 塞假实现」的兜底，语义上无法用描述符拦截表达
 *       （服务为 null 时调用方在 {@code transact} 之前就 NPE），但它们注入的是<b>真实 Binder
 *       子类</b>、不是反射代理，所以仍走 {@link #injectors}。</li>
 * </ul>
 */
public class HookManager {
    public static final String TAG = "HookManager";

    private static HookManager hookManager = new HookManager();

    /**
     * 只装「不是 Binder 代理」的 {@link IInjectHook}。
     *
     * <p>Binder 服务的 hook 全部在 {@link NativeBinderInterceptors#install()} 里按描述符登记，
     * 不再经过这里 —— 见类注释。</p>
     */
    private Map<Class<?>, IInjectHook> injectors = new HashMap<>();

    public static HookManager get() {
        return hookManager;
    }

    public void init() {
        if (ProcessCore.getInstance().isVirtualProcess()) {
            // 第一步：装 native binder 拦截并按描述符登记全部服务的 hook。
            //
            // 顺序是语义性的：NativeBinderInterceptors.install() 内部会先 native attach + 装
            // inline hook，再下发描述符（登记项要携带 attach 阶段才造得出的 Java 令牌）。
            // 它自己吞掉所有异常 —— 装不上只意味着「本进程这一套 hook 不生效」，绝不能中断启动。
            NativeBinderInterceptors.install();

            // 第二步：剩下的非 Binder-代理注入器。
            //
            // HCallbackStub 换的是 ActivityThread.mH 的 Handler.Callback（消息分发，不是 binder）；
            // AppInstrumentation 换的是 Instrumentation（生命周期插桩）；
            // PermissionCacheCompat 只做反射式权限缓存修正。三者在旧模型下也是 IInjectHook，
            // 与 Binder 代理无关，保持不变。
            addInjector(new HCallbackStub());
            addInjector(AppInstrumentation.get());
            addInjector(new PermissionCacheCompat());

            // 第三步：「系统缺这个服务」的兜底。
            //
            // 这三个的语义是「ServiceManager.checkService(name) == null 时往 sCache 塞一个假实现」。
            // native 拦截<b>做不到</b>这件事：服务为 null 时调用方在 transact 之前就可能 NPE。
            // 但它们塞进去的是真实 Binder 子类（Xxx.Stub 的匿名子类），不是反射代理，
            // 不违反「无动态代理」的目标，所以保留在 injectors 里。
            if (BuildCompat.isN()) {
                addInjector(new WifiScannerStub());
            }
            if (BuildCompat.isPie()) {
                addInjector(new SystemUpdateStub());
                addInjector(new LockSettingsStub());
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
                value.injectHook();
                if (value.isBadEnv()) {
                    Log.e(TAG, "injectAll: " + value.getClass().getSimpleName() + " is bad env");
                }
            } catch (Throwable t) {
                // One broken injector must not prevent the remaining ones from being installed.
                Log.e(TAG, "injectHook failed: " + value.getClass().getSimpleName(), t);
            }
        }
    }
}
