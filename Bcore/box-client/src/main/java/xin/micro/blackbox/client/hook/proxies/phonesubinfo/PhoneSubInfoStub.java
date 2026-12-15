package xin.micro.blackbox.client.hook.proxies.phonesubinfo;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.config.DeviceConfig;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.hook.proxies.global.VirtualIdentity;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.phonesubinfo.PhoneSubInfoStub}.
 *
 * <p>Phone subscriber info. Rewrites the calling package so line numbers / subscriber ids are
 * reported for the host package. (VirtualBox's {@code VDeviceConfig}-based fake ids are not ported
 * because BlackBox has no device-config subsystem yet.)</p>
 *
 * <p>旧代码里的 {@code getDeviceIdForSubscriber} / {@code getMeidForSlot} / {@code getGroupIdLevel1}
 * 在 Android 16 的 {@code IPhoneSubInfo.aidl} 中已不存在（前两者有 {@code getDeviceId} /
 * {@code getImeiForSubscriber} 等替代名），按契约不登记。</p>
 */
public final class PhoneSubInfoStub {
    private static final String TAG = "PhoneSubInfoStub";
    /** AIDL 的 {@code DESCRIPTOR}。 */
    private static final String DESCRIPTOR = "com.android.internal.telephony.IPhoneSubInfo";
    /** ServiceManager 里的名字。 */
    private static final String SERVICE = "iphonesubinfo";

    private PhoneSubInfoStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; phone-subscriber-info hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            // Ported from VirtualBox phonesubinfo/MethodProxies (which fakes these from VDeviceConfig).
            // BlackBox has no device config, so - consistent with TelephonyManagerStub - the hardware
            // identifiers are blanked instead of forwarded to the real service.
            hooks.put("getDeviceId", new EmptyIdentifierHook(false));
            hooks.put("getDeviceIdForPhone", new EmptyIdentifierHook(false));
            hooks.put("getImeiForSubscriber", new EmptyIdentifierHook(false));
            hooks.put("getIccSerialNumber", new EmptyIdentifierHook(true));
            hooks.put("getIccSerialNumberForSubscriber", new EmptyIdentifierHook(true));

            hooks.put("getNaiForSubscriber", new ReplacePkgHook("getNaiForSubscriber",
                    ReplacePkgHook.LAST));
            hooks.put("getDeviceSvn", new ReplacePkgHook("getDeviceSvn", ReplacePkgHook.FIRST));
            hooks.put("getDeviceSvnUsingSubId",
                    new ReplacePkgHook("getDeviceSvnUsingSubId", ReplacePkgHook.LAST));

            // IMSI is a hardware identifier: forwarding it (even with a rewritten calling package)
            // exposes the host device's subscriber. Blank it, or use the configured fake.
            hooks.put("getSubscriberId", new SubscriberIdHook());
            hooks.put("getSubscriberIdForSubscriber", new SubscriberIdHook());

            hooks.put("getGroupIdLevel1ForSubscriber",
                    new ReplacePkgHook("getGroupIdLevel1ForSubscriber", ReplacePkgHook.LAST));
            hooks.put("getLine1AlphaTag", new ReplacePkgHook("getLine1AlphaTag",
                    ReplacePkgHook.FIRST));
            hooks.put("getLine1AlphaTagForSubscriber",
                    new ReplacePkgHook("getLine1AlphaTagForSubscriber", ReplacePkgHook.LAST));
            hooks.put("getMsisdn", new ReplacePkgHook("getMsisdn", ReplacePkgHook.FIRST));
            hooks.put("getMsisdnForSubscriber",
                    new ReplacePkgHook("getMsisdnForSubscriber", ReplacePkgHook.LAST));
            hooks.put("getVoiceMailNumber", new ReplacePkgHook("getVoiceMailNumber",
                    ReplacePkgHook.FIRST));
            hooks.put("getVoiceMailNumberForSubscriber",
                    new ReplacePkgHook("getVoiceMailNumberForSubscriber", ReplacePkgHook.LAST));
            hooks.put("getVoiceMailAlphaTag", new ReplacePkgHook("getVoiceMailAlphaTag",
                    ReplacePkgHook.FIRST));
            hooks.put("getVoiceMailAlphaTagForSubscriber",
                    new ReplacePkgHook("getVoiceMailAlphaTagForSubscriber", ReplacePkgHook.LAST));
            hooks.put("getLine1Number", new ReplacePkgHook("getLine1Number", ReplacePkgHook.FIRST));
            hooks.put("getLine1NumberForSubscriber",
                    new ReplacePkgHook("getLine1NumberForSubscriber", ReplacePkgHook.LAST));

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register phone-subscriber-info hooks", t);
        }
    }

    /** 硬件标识符：优先用配置的假值，否则返回空串（截断型，不访问真实服务）。 */
    static final class EmptyIdentifierHook extends BinderMethodHook {
        private final boolean iccId;

        EmptyIdentifierHook(boolean iccId) {
            this.iccId = iccId;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            // Ported shape from VirtualBox phonesubinfo/MethodProxies: use the configured fake when
            // available, otherwise keep BlackBox's blank answer.
            DeviceConfig config = DeviceConfig.get();
            if (iccId) {
                if (config.hasIccId()) {
                    return config.iccId;
                }
            } else if (config.hasDeviceId()) {
                return config.deviceId;
            }
            return "";
        }
    }

    /** IMSI：配置了假值就用假值，否则空串。截断型。 */
    static final class SubscriberIdHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String fake = VirtualIdentity.subscriberIdOrNull();
            return fake != null ? fake : "";
        }
    }

    /**
     * 改包名后问真实服务。{@code FIRST} 对应旧 ReplaceCallingPkgMethodHook，{@code LAST} 对应
     * 旧 ReplaceLastPkgMethodHook。
     *
     * <p>这些方法返回 String，没有 void；但若真实服务返回 null 也必须认领（否则 native 会把
     * 原始参数再转发一遍，改写白做），thread-local 标记保证这一点。</p>
     */
    static final class ReplacePkgHook extends BinderMethodHook {
        static final int FIRST = 1;
        static final int LAST = 2;

        private final String methodName;
        private final int mode;
        private final ThreadLocal<Boolean> intercepted = new ThreadLocal<>();

        ReplacePkgHook(String methodName, int mode) {
            this.methodName = methodName;
            this.mode = mode;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            intercepted.remove();
            final boolean rewritten = mode == FIRST
                    ? MethodParameterUtils.replaceFirstAppPkg(args) != null
                    : MethodParameterUtils.replaceLastAppPkg(args) != null;
            if (!rewritten) {
                return null;
            }
            final Object result = NativeCalls.callQuietly(SERVICE, methodName, args);
            if (result == null) {
                intercepted.set(Boolean.TRUE);
            }
            return result;
        }

        @Override
        protected boolean returnsNullResult() {
            final Boolean hit = intercepted.get();
            intercepted.remove();
            return Boolean.TRUE.equals(hit);
        }
    }
}
