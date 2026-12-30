/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
package xin.micro.blackbox.client.hook.binder;

import android.os.Build;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import mirror.android.app.ILocaleManager;
import mirror.android.os.IDeviceIdentifiersPolicyService;
import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.proxies.accessibility.AccessibilityManagerStub;
import xin.micro.blackbox.client.hook.proxies.account.AccountManagerStub;
import xin.micro.blackbox.client.hook.proxies.am.ActivityManagerStub;
import xin.micro.blackbox.client.hook.proxies.am.ActivityTaskManagerStub;
import xin.micro.blackbox.client.hook.proxies.app.AlarmManagerStub;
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
import xin.micro.blackbox.client.hook.proxies.hardware.SensorPrivacyStub;
import xin.micro.blackbox.client.hook.proxies.imms.MmsStub;
import xin.micro.blackbox.client.hook.proxies.input.InputMethodManagerStub;
import xin.micro.blackbox.client.hook.proxies.isms.ISmsStub;
import xin.micro.blackbox.client.hook.proxies.isub.ISubStub;
import xin.micro.blackbox.client.hook.proxies.location.LocationManagerStub;
import xin.micro.blackbox.client.hook.proxies.media.router.MediaRouterServiceStub;
import xin.micro.blackbox.client.hook.proxies.miui.MiuiSecurityStub;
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
import xin.micro.blackbox.client.hook.proxies.pm.PackageManagerStub;
import xin.micro.blackbox.client.hook.proxies.pm.ShortcutManagerStub;
import xin.micro.blackbox.client.hook.proxies.power.PowerManagerStub;
import xin.micro.blackbox.client.hook.proxies.search.SearchManagerStub;
import xin.micro.blackbox.client.hook.proxies.session.MediaSessionManagerStub;
import xin.micro.blackbox.client.hook.proxies.storage_stats.StorageStatsStub;
import xin.micro.blackbox.client.hook.proxies.telecom.TelecomManagerStub;
import xin.micro.blackbox.client.hook.proxies.telephony.HwTelephonyStub;
import xin.micro.blackbox.client.hook.proxies.telephony.TelephonyManagerStub;
import xin.micro.blackbox.client.hook.proxies.telephony.TelephonyRegistryStub;
import xin.micro.blackbox.client.hook.proxies.usage.UsageStatsManagerStub;
import xin.micro.blackbox.client.hook.proxies.vibrator.VibratorManagerStub;
import xin.micro.blackbox.client.hook.proxies.vibrator.VibratorStub;
import xin.micro.blackbox.client.hook.proxies.view.AutofillManagerStub;
import xin.micro.blackbox.client.hook.proxies.view.GraphicsStatsStub;
import xin.micro.blackbox.client.hook.proxies.view.SensitiveContentProtectionStub;
import xin.micro.blackbox.client.hook.proxies.vm.WindowSessionStub;
import xin.micro.blackbox.client.hook.proxies.wallpaper.WallpaperManagerStub;
import xin.micro.blackbox.client.hook.proxies.wifi.WifiManagerStub;
import xin.micro.blackbox.utils.Md5Utils;
import xin.micro.blackbox.utils.compat.BuildCompat;

/** native binder 拦截的接口登记处：HookManager.init() 第一步调用 install()，先装 native hook 再逐服务登记。 */
public final class NativeBinderInterceptors {
    private static final String TAG = "NativeBinderStubs";

    private NativeBinderInterceptors() {
    }

    // 幂等；装不上只意味着本进程这套 binder hook 不生效，绝不抛异常打断启动。
    public static void install() {
        try {
            NativeBinderRegistry.install();
            if (!NativeBinderRegistry.isInstalled()) {
                Log.w(TAG, "native binder interception unavailable; "
                        + "binder hooks stay un-hooked in this process");
                return;
            }
            registerAll();
            Log.i(TAG, "native binder interception ready: "
                    + NativeBinderRegistry.count() + " interfaces registered");
        } catch (Throwable t) {
            // 最后一道：注册期异常不得影响后续启动流程。
            Log.e(TAG, "native binder interception setup failed; all binder hooks stay off", t);
        }
    }

    // 每组单独 try/catch：一个服务失败不影响后面；版本/ROM 判据与原 BuildCompat 保持一致。
    private static void registerAll() {
        registerDeviceIdentifiers();
        PackageManagerStub.register();

        safely("ActivityManagerStub", ActivityManagerStub::register);
        if (BuildCompat.isQ()) {
            safely("ActivityTaskManagerStub", ActivityTaskManagerStub::register);
        }
        safely("LauncherAppsStub", LauncherAppsStub::register);
        if (BuildCompat.isN_MR1()) {
            safely("ShortcutManagerStub", ShortcutManagerStub::register);
        }
        safely("SearchManagerStub", SearchManagerStub::register);

        if (BuildCompat.isR()) {
            safely("PermissionManagerStub", PermissionManagerStub::register);
        }
        safely("UriGrantsManagerStub", UriGrantsManagerStub::register);
        safely("AppOpsManagerStub", AppOpsManagerStub::register);
        if (mirror.com.android.internal.app.ISmtOpsService.TYPE != null) {
            safely("SmtOpsManagerStub", SmtOpsManagerStub::register);
        }
        if (mirror.oem.IFlymePermissionService.TYPE != null) {
            safely("FlymePermissionServiceStub", FlymePermissionServiceStub::register);
        }

        safely("NotificationManagerStub", NotificationManagerStub::register);

        safely("AlarmManagerStub", AlarmManagerStub::register);
        safely("JobServiceStub", JobServiceStub::register);
        safely("AppWidgetManagerStub", AppWidgetManagerStub::register);

        safely("ContentServiceStub", ContentServiceStub::register);
        safely("RestrictionsManagerStub", RestrictionsManagerStub::register);
        safely("AccountManagerStub", AccountManagerStub::register);

        safely("UserManagerStub", UserManagerStub::register);
        safely("StorageManagerStub", StorageManagerStub::register);
        if (BuildCompat.isOreo()) {
            safely("StorageStatsStub", StorageStatsStub::register);
        }
        if (BuildCompat.isL()) {
            safely("UsageStatsManagerStub", UsageStatsManagerStub::register);
            safely("PersistentDataBlockServiceStub", PersistentDataBlockServiceStub::register);
        }

        safely("WindowSessionStub", WindowSessionStub::register);
        safely("DisplayManagerStub", DisplayManagerStub::register);
        safely("MediaSessionManagerStub", MediaSessionManagerStub::register);
        safely("MediaRouterServiceStub", MediaRouterServiceStub::register);
        safely("WallpaperManagerStub", WallpaperManagerStub::register);

        safely("PowerManagerStub", PowerManagerStub::register);
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) {
            safely("VibratorStub", VibratorStub::register);
        } else {
            // S+ 由 VibratorManagerService 取代旧 VibratorService。
            safely("VibratorManagerStub", VibratorManagerStub::register);
        }
        safely("ClipBoardStub", ClipBoardStub::register);
        safely("InputMethodManagerStub", InputMethodManagerStub::register);
        if (BuildCompat.isS()) {
            // 12.0 sensor-privacy。
            safely("SensorPrivacyStub", SensorPrivacyStub::register);
        }
        if (Build.VERSION.SDK_INT >= 34) {
            safely("SensitiveContentProtectionStub", SensitiveContentProtectionStub::register);
        }

        safely("ConnectivityManagerStub", ConnectivityManagerStub::register);
        safely("NetworkManagementStub", NetworkManagementStub::register);
        safely("WifiManagerStub", WifiManagerStub::register);
        safely("BluetoothStub", BluetoothStub::register);

        safely("LocationManagerStub", LocationManagerStub::register);

        safely("TelephonyManagerStub", TelephonyManagerStub::register);
        safely("TelephonyRegistryStub", TelephonyRegistryStub::register);
        safely("ISmsStub", ISmsStub::register);
        safely("PhoneSubInfoStub", PhoneSubInfoStub::register);
        if (BuildCompat.isL()) {
            safely("ISubStub", ISubStub::register);
            safely("MmsStub", MmsStub::register);
            safely("TelecomManagerStub", TelecomManagerStub::register);
        }
        if (BuildCompat.isEmui()) {
            safely("HwTelephonyStub", HwTelephonyStub::register);
        }
        if (BuildCompat.isM()) {
            safely("FingerprintManagerStub", FingerprintManagerStub::register);
        }

        safely("AudioManagerStub", AudioManagerStub::register);
        safely("DevicePolicyManagerStub", DevicePolicyManagerStub::register);
        safely("BackupManagerStub", BackupManagerStub::register);
        if (BuildCompat.isN()) {
            safely("BatteryStatsHub", BatteryStatsHub::register);
        }
        if (BuildCompat.isOreo()) {
            safely("ContextHubServiceStub", ContextHubServiceStub::register);
            safely("AutofillManagerStub", AutofillManagerStub::register);
        }
        if (BuildCompat.isM()) {
            safely("GraphicsStatsStub", GraphicsStatsStub::register);
        }
        safely("DropBoxManagerStub", DropBoxManagerStub::register);

        safely("AccessibilityManagerStub", AccessibilityManagerStub::register);

        safely("RoleManagerStub", RoleManagerStub::register);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU
                && ILocaleManager.TYPE != null) {
            // 13.0 per-app locale；访客 <clinit> 调 setApplicationLocales 会查 uid/包名。
            safely("LocaleManagerStub", LocaleManagerStub::register);
        }

        if (BuildCompat.isMiui()) {
            safely("MiuiSecurityStub", MiuiSecurityStub::register);
        }
        safely("GmsServiceStub", GmsServiceStub::register);
    }

    // 单个服务登记失败只让它自己没有 hook。
    private static void safely(String name, Registrar registrar) {
        try {
            registrar.register();
        } catch (Throwable t) {
            Log.e(TAG, "unable to register " + name + "; its hooks stay un-installed", t);
        }
    }

    // android.os.IDeviceIdentifiersPolicyService.getSerialForPackage → 宿主包名 md5（每次现算）。
    private static void registerDeviceIdentifiers() {
        Class<?> interfaceClass = IDeviceIdentifiersPolicyService.TYPE;
        if (interfaceClass == null) {
            // Android 8 之前没有该接口。
            Log.i(TAG, "IDeviceIdentifiersPolicyService is absent on this ROM, skip");
            return;
        }

        Map<String, BinderMethodHook> hooks = new HashMap<>();
        hooks.put("getSerialForPackage", new BinderMethodHook() {
            @Override
            protected Object beforeHook(Object[] args) {
                return Md5Utils.md5(ClientCore.getInstance().getHostPackageName());
            }
        });

        NativeBinderRegistry.register(new NativeBinderRegistry.Interface(
                "android.os.IDeviceIdentifiersPolicyService", interfaceClass, hooks));
    }

    private interface Registrar {
        void register();
    }
}
