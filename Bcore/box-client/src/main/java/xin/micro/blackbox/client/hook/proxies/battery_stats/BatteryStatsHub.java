package xin.micro.blackbox.client.hook.proxies.battery_stats;

import android.os.Process;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.server.user.BUserHandle;

/**
 * Battery-stats service ({@code batterystats})，走 native binder 拦截。
 *
 * <p>Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.battery_stats.BatteryStatsHub}. {@code takeUidSnapshot} needs
 * the BATTERY_STATS permission, so a vapp would get a {@code SecurityException}; the hook rewrites
 * the uid and returns {@code null} instead of crashing.</p>
 *
 * <p>迁移后不再写 {@code ServiceManager.sCache}，也不再反射写
 * {@code SystemHealthManager.mBatteryStats}。</p>
 */
public final class BatteryStatsHub {
    private static final String TAG = "BatteryStatsHub";
    /**
     * AIDL 的 {@code DESCRIPTOR}（注意在 {@code com.android.internal.app} 包下）。
     */
    private static final String DESCRIPTOR = "com.android.internal.app.IBatteryStats";
    /**
     * ServiceManager 里的名字。
     */
    private static final String SERVICE = "batterystats";

    private BatteryStatsHub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; battery stats hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("takeUidSnapshot", new TakeUidSnapshotHook());
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register battery stats hooks", t);
        }
    }

    /**
     * {@code takeUidSnapshot(int uid)}：把虚拟 uid 改写成宿主 uid 后问真实服务；真实服务抛异常
     * （典型是 {@code SecurityException}）时返回 {@code null}，不让异常冒到访客进程。
     *
     * <p>旧实现靠 {@code ReplaceLastUidMethodHook} 只改最后一个 Integer；这里保留同样的判据，
     * 并始终认领（{@code returnsNullResult} 为 true，避免降级返回 null 时 native 又转发原始
     * 参数再抛一次）。</p>
     */
    static final class TakeUidSnapshotHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null) {
                for (int i = args.length - 1; i >= 0; i--) {
                    if (args[i] instanceof Integer) {
                        int uid = (int) args[i];
                        if (uid == BClient.getVuid()
                                || uid == BUserHandle.getAppId(Process.myUid())) {
                            args[i] = Process.myUid();
                        }
                        break;
                    }
                }
            }
            return NativeCalls.callQuietly(SERVICE, "takeUidSnapshot", args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
