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

/**
 * 走 native binder 拦截（而不是 {@code java.lang.reflect.Proxy}）的接口登记处。
 *
 * <p>{@code HookManager.init()} 的第一句就是 {@link #install()}。这里登记的描述符会由 native 侧
 * {@code binder_hook.c} 在 {@code IPCThreadState::transact} 上就地匹配、就地完成，请求不进具名
 * 驱动。收益：这条链路上不再有 {@code java.lang.reflect.Proxy} 对象流到 JNI 里 —— 一旦有 native
 * 代码（系统库、厂商 so、framework 的 JNI）通过 JNI 回调那个 proxy，ART 的 CheckJNI 会因
 * {@code Proxy} 的 dex cache 与接口方法 dex_method_index 不同源而直接 abort
 * （详见 {@code AGENTS_MEMORY} §3.3）。</p>
 *
 * <h3>顺序</h3>
 * <p>{@link NativeBinderRegistry#install()} 必须先跑完（native attach + 装 inline hook），
 * 之后每个 {@code XxxStub.register()} 才会真正下发描述符 —— 登记项要携带 attach 阶段才造得出的
 * Java 令牌。所以本类严格「先 install、后逐个 register」。</p>
 *
 * <h3>失败策略</h3>
 * <p>每一组登记都自己吞异常；本类再包一层兜底。装不上只意味着「本进程这一套 hook 不生效」，
 * 绝不能因为这里失败而中断启动。</p>
 *
 * <h3>条件登记</h3>
 * <p>版本 / ROM 相关的服务（{@code smtops}、{@code flyme_permission}、{@code locale}、
 * {@code sensor_privacy}、{@code sensitive_content_protection}、{@code miui.security}、
 * {@code gms}）保留原来的 {@code BuildCompat} 判据。判据不成立时<b>不登记</b>，
 * 与旧模型下「不 addInjector」等价。</p>
 */
public final class NativeBinderInterceptors {
    private static final String TAG = "NativeBinderStubs";

    private NativeBinderInterceptors() {
    }

    /**
     * 装 hook 并登记全部走 native 拦截的接口。幂等。
     */
    public static void install() {
        try {
            NativeBinderRegistry.install();
            if (!NativeBinderRegistry.isInstalled()) {
                // native 拦截装不上：这些接口在本进程里就完全没有 hook 了。明确打日志，
                // 别让「设备序列号没被伪造」变成一个需要靠猜的现象。
                Log.w(TAG, "native binder interception is unavailable; "
                        + "every binder hook below stays un-hooked in this process");
                return;
            }
            registerAll();
            Log.i(TAG, "native binder interception ready: "
                    + NativeBinderRegistry.count() + " interfaces registered");
        } catch (Throwable t) {
            // 本方法是 HookManager.init() 的第一句。抛出去会让整轮注入一个 hook 都不装，
            // 代价远大于「这套钩子不生效」。各组登记内部已各自降级，这里是最后一道。
            Log.e(TAG, "native binder interception setup failed; all binder hooks stay off", t);
        }
    }

    /**
     * 逐个服务登记。
     *
     * <p>每条都单独包 {@code try/catch}：一个接口的注册期异常（最典型的是某个
     * {@code Parcelable} 的 {@code CREATOR} 在当前 ROM 上解析不到）不能让后面的服务全部失去 hook。</p>
     */
    private static void registerAll() {
        registerDeviceIdentifiers();
        PackageManagerStub.register();

        // ---- 应用 / 进程管理（最大的一族） ----
        safely("ActivityManagerStub", new Registrar() {
            @Override
            public void register() {
                ActivityManagerStub.register();
            }
        });
        if (BuildCompat.isQ()) {
            safely("ActivityTaskManagerStub", new Registrar() {
                @Override
                public void register() {
                    ActivityTaskManagerStub.register();
                }
            });
        }

        // ---- 包 / 应用可见性 ----
        safely("LauncherAppsStub", new Registrar() {
            @Override
            public void register() {
                LauncherAppsStub.register();
            }
        });
        if (BuildCompat.isN_MR1()) {
            safely("ShortcutManagerStub", new Registrar() {
                @Override
                public void register() {
                    ShortcutManagerStub.register();
                }
            });
        }
        safely("SearchManagerStub", new Registrar() {
            @Override
            public void register() {
                SearchManagerStub.register();
            }
        });

        // ---- 权限 ----
        if (BuildCompat.isR()) {
            safely("PermissionManagerStub", new Registrar() {
                @Override
                public void register() {
                    PermissionManagerStub.register();
                }
            });
        }
        safely("UriGrantsManagerStub", new Registrar() {
            @Override
            public void register() {
                UriGrantsManagerStub.register();
            }
        });
        safely("AppOpsManagerStub", new Registrar() {
            @Override
            public void register() {
                AppOpsManagerStub.register();
            }
        });
        // Samsung SMT app-ops service (present only on some Samsung ROMs)
        if (mirror.com.android.internal.app.ISmtOpsService.TYPE != null) {
            safely("SmtOpsManagerStub", new Registrar() {
                @Override
                public void register() {
                    SmtOpsManagerStub.register();
                }
            });
        }
        // Meizu Flyme permission service
        if (mirror.oem.IFlymePermissionService.TYPE != null) {
            safely("FlymePermissionServiceStub", new Registrar() {
                @Override
                public void register() {
                    FlymePermissionServiceStub.register();
                }
            });
        }

        // ---- 通知 ----
        safely("NotificationManagerStub", new Registrar() {
            @Override
            public void register() {
                NotificationManagerStub.register();
            }
        });

        // ---- 定时 / 作业 / 小部件 ----
        safely("AlarmManagerStub", new Registrar() {
            @Override
            public void register() {
                AlarmManagerStub.register();
            }
        });
        safely("JobServiceStub", new Registrar() {
            @Override
            public void register() {
                JobServiceStub.register();
            }
        });
        safely("AppWidgetManagerStub", new Registrar() {
            @Override
            public void register() {
                AppWidgetManagerStub.register();
            }
        });

        // ---- 内容 / 账户 ----
        safely("ContentServiceStub", new Registrar() {
            @Override
            public void register() {
                ContentServiceStub.register();
            }
        });
        safely("RestrictionsManagerStub", new Registrar() {
            @Override
            public void register() {
                RestrictionsManagerStub.register();
            }
        });
        safely("AccountManagerStub", new Registrar() {
            @Override
            public void register() {
                AccountManagerStub.register();
            }
        });

        // ---- 账号 / 用户 / 存储 ----
        safely("UserManagerStub", new Registrar() {
            @Override
            public void register() {
                UserManagerStub.register();
            }
        });
        safely("StorageManagerStub", new Registrar() {
            @Override
            public void register() {
                StorageManagerStub.register();
            }
        });
        if (BuildCompat.isOreo()) {
            safely("StorageStatsStub", new Registrar() {
                @Override
                public void register() {
                    StorageStatsStub.register();
                }
            });
        }
        if (BuildCompat.isL()) {
            safely("UsageStatsManagerStub", new Registrar() {
                @Override
                public void register() {
                    UsageStatsManagerStub.register();
                }
            });
            safely("PersistentDataBlockServiceStub", new Registrar() {
                @Override
                public void register() {
                    PersistentDataBlockServiceStub.register();
                }
            });
        }

        // ---- 窗口 / 显示 / 会话 ----
        // WindowManagerStub 已整个删除：它原本只做 openSession 包装（把 IWindowSession 包一层
        // reflect.Proxy）与两处已不存在的 overridePendingAppTransition。现在 session 的 hook
        // 由 WindowSessionStub 直接按描述符 android.view.IWindowSession 登记，不再需要包装对象。
        safely("WindowSessionStub", new Registrar() {
            @Override
            public void register() {
                WindowSessionStub.register();
            }
        });
        safely("DisplayManagerStub", new Registrar() {
            @Override
            public void register() {
                DisplayManagerStub.register();
            }
        });
        safely("MediaSessionManagerStub", new Registrar() {
            @Override
            public void register() {
                MediaSessionManagerStub.register();
            }
        });
        safely("MediaRouterServiceStub", new Registrar() {
            @Override
            public void register() {
                MediaRouterServiceStub.register();
            }
        });
        safely("WallpaperManagerStub", new Registrar() {
            @Override
            public void register() {
                WallpaperManagerStub.register();
            }
        });

        // ---- 电源 / 振动 / 剪贴板 / 触摸 ----
        safely("PowerManagerStub", new Registrar() {
            @Override
            public void register() {
                PowerManagerStub.register();
            }
        });
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) {
            // 该类自 Android 12 (API 31) 起被 VibratorManagerService 取代，不再存在。
            safely("VibratorStub", new Registrar() {
                @Override
                public void register() {
                    VibratorStub.register();
                }
            });
        } else {
            // S+ 的替代服务。此前 S+ 上完全没有人接管振动：系统按 (uid, opPkg) 查 OP_VIBRATE
            // 时对不上，振动静默失效，部分 ROM 直接抛 SecurityException。
            safely("VibratorManagerStub", new Registrar() {
                @Override
                public void register() {
                    VibratorManagerStub.register();
                }
            });
        }
        safely("ClipBoardStub", new Registrar() {
            @Override
            public void register() {
                ClipBoardStub.register();
            }
        });
        safely("InputMethodManagerStub", new Registrar() {
            @Override
            public void register() {
                InputMethodManagerStub.register();
            }
        });
        if (BuildCompat.isS()) {
            // 12.0 sensor-privacy toggle (must never mask the guest's own mic/camera permission).
            safely("SensorPrivacyStub", new Registrar() {
                @Override
                public void register() {
                    SensorPrivacyStub.register();
                }
            });
        }
        if (Build.VERSION.SDK_INT >= 34) {
            // 14.0 sensitive-content protection service.
            safely("SensitiveContentProtectionStub", new Registrar() {
                @Override
                public void register() {
                    SensitiveContentProtectionStub.register();
                }
            });
        }

        // ---- 网络 ----
        safely("ConnectivityManagerStub", new Registrar() {
            @Override
            public void register() {
                ConnectivityManagerStub.register();
            }
        });
        safely("NetworkManagementStub", new Registrar() {
            @Override
            public void register() {
                NetworkManagementStub.register();
            }
        });
        safely("WifiManagerStub", new Registrar() {
            @Override
            public void register() {
                WifiManagerStub.register();
            }
        });
        safely("BluetoothStub", new Registrar() {
            @Override
            public void register() {
                BluetoothStub.register();
            }
        });

        // ---- 定位 ----
        safely("LocationManagerStub", new Registrar() {
            @Override
            public void register() {
                LocationManagerStub.register();
            }
        });

        // ---- 语音 / 电话 ----
        safely("TelephonyManagerStub", new Registrar() {
            @Override
            public void register() {
                TelephonyManagerStub.register();
            }
        });
        safely("TelephonyRegistryStub", new Registrar() {
            @Override
            public void register() {
                TelephonyRegistryStub.register();
            }
        });
        safely("ISmsStub", new Registrar() {
            @Override
            public void register() {
                ISmsStub.register();
            }
        });
        safely("PhoneSubInfoStub", new Registrar() {
            @Override
            public void register() {
                PhoneSubInfoStub.register();
            }
        });
        if (BuildCompat.isL()) {
            safely("ISubStub", new Registrar() {
                @Override
                public void register() {
                    ISubStub.register();
                }
            });
            safely("MmsStub", new Registrar() {
                @Override
                public void register() {
                    MmsStub.register();
                }
            });
            safely("TelecomManagerStub", new Registrar() {
                @Override
                public void register() {
                    TelecomManagerStub.register();
                }
            });
        }
        // Huawei-only telephony service
        if (BuildCompat.isEmui()) {
            safely("HwTelephonyStub", new Registrar() {
                @Override
                public void register() {
                    HwTelephonyStub.register();
                }
            });
        }
        if (BuildCompat.isM()) {
            safely("FingerprintManagerStub", new Registrar() {
                @Override
                public void register() {
                    FingerprintManagerStub.register();
                }
            });
        }

        // ---- 音频 / 策略 / 备份 ----
        safely("AudioManagerStub", new Registrar() {
            @Override
            public void register() {
                AudioManagerStub.register();
            }
        });
        safely("DevicePolicyManagerStub", new Registrar() {
            @Override
            public void register() {
                DevicePolicyManagerStub.register();
            }
        });
        safely("BackupManagerStub", new Registrar() {
            @Override
            public void register() {
                BackupManagerStub.register();
            }
        });
        if (BuildCompat.isN()) {
            safely("BatteryStatsHub", new Registrar() {
                @Override
                public void register() {
                    BatteryStatsHub.register();
                }
            });
        }
        if (BuildCompat.isOreo()) {
            safely("ContextHubServiceStub", new Registrar() {
                @Override
                public void register() {
                    ContextHubServiceStub.register();
                }
            });
            safely("AutofillManagerStub", new Registrar() {
                @Override
                public void register() {
                    AutofillManagerStub.register();
                }
            });
        }
        if (BuildCompat.isM()) {
            safely("GraphicsStatsStub", new Registrar() {
                @Override
                public void register() {
                    GraphicsStatsStub.register();
                }
            });
        }
        safely("DropBoxManagerStub", new Registrar() {
            @Override
            public void register() {
                DropBoxManagerStub.register();
            }
        });

        // ---- 无障碍 ----
        safely("AccessibilityManagerStub", new Registrar() {
            @Override
            public void register() {
                AccessibilityManagerStub.register();
            }
        });

        // ---- 角色 / 语言 ----
        // 角色管理（默认浏览器 / 短信 / 桌面）：10+ 才有。此前完全没有代理，访客问
        // 「我是不是默认浏览器」时带着自己的包名落到真实服务，要么 SecurityException，
        // 要么恒 false。
        safely("RoleManagerStub", new Registrar() {
            @Override
            public void register() {
                RoleManagerStub.register();
            }
        });
        // 13.0 per-app locale，否则 vapp 在 <clinit> 里调 setApplicationLocales
        // 会因 uid/包名不匹配抛 SecurityException。
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU
                && ILocaleManager.TYPE != null) {
            safely("LocaleManagerStub", new Registrar() {
                @Override
                public void register() {
                    LocaleManagerStub.register();
                }
            });
        }

        // ---- 厂商 ----
        if (BuildCompat.isMiui()) {
            safely("MiuiSecurityStub", new Registrar() {
                @Override
                public void register() {
                    MiuiSecurityStub.register();
                }
            });
        }
        // Google Play services broker (skipped when GMS classes / the service are unavailable).
        safely("GmsServiceStub", new Registrar() {
            @Override
            public void register() {
                GmsServiceStub.register();
            }
        });
    }

    /**
     * 跑一个登记动作，吞掉异常。
     *
     * <p>注册期的失败面很宽（{@code Class.forName} 拿不到 @hide 接口、某个 {@code Parcelable}
     * 的 {@code CREATOR} 解析不到、厂商 ROM 上常量对不上……），而代价不对等：一个服务登记失败
     * 只该让它自己没有 hook，绝不该让后面几十个服务一起失去 hook。</p>
     */
    private static void safely(String name, Registrar registrar) {
        try {
            registrar.register();
        } catch (Throwable t) {
            Log.e(TAG, "unable to register " + name + "; its hooks stay un-installed", t);
        }
    }

    /**
     * {@code android.os.IDeviceIdentifiersPolicyService}：{@code getSerialForPackage}
     * 返回访客的伪序列号（宿主包名的 md5）。
     *
     * <p>原实现是 {@code DeviceIdentifiersPolicyStub}（继承 {@code BinderInvocationStub}），
     * 已经把 {@code device_identifiers} 从 {@code ServiceManager.sCache} 里换成了 proxy。
     * 现在不需要换缓存：调用发出时在本进程的 {@code IPCThreadState::transact} 上被拦下，
     * 就地回一个假的 String，请求根本没有离开进程。</p>
     */
    private static void registerDeviceIdentifiers() {
        Class<?> interfaceClass = IDeviceIdentifiersPolicyService.TYPE;
        if (interfaceClass == null) {
            // Android 8 之前没有这个接口；老 ROM 上跳过即可。
            Log.i(TAG, "IDeviceIdentifiersPolicyService is absent on this ROM, skip");
            return;
        }

        Map<String, BinderMethodHook> hooks = new HashMap<>();
        hooks.put("getSerialForPackage", new BinderMethodHook() {
            @Override
            protected Object beforeHook(Object[] args) {
                // 与旧实现逐字一致：不看参数，直接给宿主包名的 md5。
                // 用 beforeHook（而不是预先算好、固定返回值的 hook）是为了保持「每次调用现算」的语义，
                // 不引入「必须在某处初始化完成后才能登记」的隐藏时序依赖。
                return Md5Utils.md5(ClientCore.getInstance().getHostPackageName());
            }
        });

        NativeBinderRegistry.register(new NativeBinderRegistry.Interface(
                "android.os.IDeviceIdentifiersPolicyService", interfaceClass, hooks));
    }

    /**
     * 一个登记动作。用接口而不是反射，是为了让「哪些服务被登记了」在源码里可直接搜索到。
     */
    private interface Registrar {
        void register();
    }
}
