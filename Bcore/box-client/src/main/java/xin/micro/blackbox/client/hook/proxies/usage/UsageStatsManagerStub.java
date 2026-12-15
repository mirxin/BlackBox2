package xin.micro.blackbox.client.hook.proxies.usage;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * Usage-stats service ({@code usagestats})，走 native binder 拦截。
 *
 * <p>Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.usage.UsageStatsManagerStub}. Scopes usage-stats queries to the
 * host package by rewriting the calling package before asking the real service.</p>
 *
 * <p><b>AIDL 方法名核对（AOSP 16 / rec）</b>：旧代码登记的 {@code queryConfigurations} 在该
 * AIDL 里不存在，真实方法名是 {@code queryConfigurationStats}（客户端
 * {@code UsageStatsManager.queryConfigurations} 调的就是它），这里按实际名字登记；
 * {@code whitelistAppTemporarily} 已不在 {@code IUsageStatsManager} 上（迁移到
 * {@code PowerExemptionManager} / {@code IWhitelistManager}），无法登记，故丢弃
 * （旧语义也只是改写包名后转发）。</p>
 */
public final class UsageStatsManagerStub {
    private static final String TAG = "UsageStatsManagerStub";
    /** AIDL 的 {@code DESCRIPTOR}。 */
    private static final String DESCRIPTOR = "android.app.usage.IUsageStatsManager";
    /** ServiceManager 里的名字（{@code Context.USAGE_STATS_SERVICE}）。 */
    private static final String SERVICE = "usagestats";

    private UsageStatsManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; usage stats hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("queryUsageStats", new ReplaceCallingPkgHook("queryUsageStats"));
            hooks.put("queryConfigurationStats",
                    new ReplaceCallingPkgHook("queryConfigurationStats"));
            hooks.put("queryEvents", new ReplaceCallingPkgHook("queryEvents"));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register usage stats hooks", t);
        }
    }

    /**
     * 把调用方包名换成宿主包名后问真实服务。
     *
     * <p>旧实现是 {@code ReplaceLastPkgMethodHook}（最后一个 String 才是 callingPackage）；
     * 这里同样改写最后一个 String 并始终认领（返回 null 时由 {@code returnsNullResult} 兜底，
     * 避免 native 又把原始参数转发一遍）。</p>
     */
    static final class ReplaceCallingPkgHook extends BinderMethodHook {
        private final String method;

        ReplaceCallingPkgHook(String method) {
            this.method = method;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceLastAppPkg(args);
            try {
                return NativeCalls.call(SERVICE, method, args);
            } catch (RuntimeException e) {
                throw e;
            } catch (Error e) {
                throw e;
            } catch (Throwable t) {
                throw new RuntimeException(t);
            }
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
