package xin.micro.blackbox.client.hook.proxies.telephony;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.utils.compat.BuildCompat;

/**
 * Telephony service ({@code ITelephony})，走 native binder 拦截。
 *
 * <p>Original BlackBox stub only faked {@code getDeviceId}/{@code getImeiForSlot}/{@code
 * isUserDataEnabled}. Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.telephony.TelephonyStub}: the rest of the calling-package
 * rewrites that stop a vapp from querying another package's telephony state.</p>
 *
 * <p>VirtualBox's {@code VDeviceConfig}-based fake device ids and fake cell-location hooks are not
 * ported (BlackBox has no device-config / virtual-location subsystem); BlackBox's existing empty
 * device-id results are kept as they are strictly more private.</p>
 *
 * <p>迁到 native 拦截后：不再往 {@code ServiceManager.sCache} 塞代理，也不再写系统单例字段。
 * 截断型 hook 直接在 {@link #beforeHook} 里给值；改包名的 hook 用改写后的参数调
 * {@link NativeCalls} 代问真实服务（native 侧同接口重入闸门保证不会递归）。</p>
 */
public final class TelephonyManagerStub {
    private static final String TAG = "TelephonyManagerStub";
    /** AIDL 的 {@code DESCRIPTOR}，与 ITelephony.aidl 的接口全限定名一致。 */
    private static final String DESCRIPTOR = "com.android.internal.telephony.ITelephony";
    /** ServiceManager 里的名字（{@code Context.TELEPHONY_SERVICE}）。 */
    private static final String SERVICE = "phone";

    private TelephonyManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; telephony hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();

            // Device identifiers: keep BlackBox's blank answers (VirtualBox would use VDeviceConfig).
            hooks.put("getDeviceId", new ConstantHook(""));
            hooks.put("getImeiForSlot", new ConstantHook(""));
            hooks.put("getMeidForSlot", new ConstantHook(""));
            hooks.put("isUserDataEnabled", new ConstantHook(Boolean.TRUE));

            // Phone number / display
            hooks.put("getLine1NumberForDisplay",
                    new RewritePkgHook("getLine1NumberForDisplay", RewritePkgHook.LAST));
            hooks.put("getLine1AlphaTagForDisplay",
                    new RewritePkgHook("getLine1AlphaTagForDisplay", RewritePkgHook.LAST));

            // Calls / SIM
            hooks.put("call", new RewritePkgHook("call", RewritePkgHook.FIRST));

            // CDMA ERI
            hooks.put("getCdmaEriIconIndex",
                    new RewritePkgHook("getCdmaEriIconIndex", RewritePkgHook.LAST));
            hooks.put("getCdmaEriIconIndexForSubscriber",
                    new RewritePkgHook("getCdmaEriIconIndexForSubscriber", RewritePkgHook.LAST));
            hooks.put("getCdmaEriIconMode",
                    new RewritePkgHook("getCdmaEriIconMode", RewritePkgHook.FIRST));
            hooks.put("getCdmaEriIconModeForSubscriber",
                    new RewritePkgHook("getCdmaEriIconModeForSubscriber", RewritePkgHook.LAST));
            hooks.put("getCdmaEriText",
                    new RewritePkgHook("getCdmaEriText", RewritePkgHook.FIRST));
            hooks.put("getCdmaEriTextForSubscriber",
                    new RewritePkgHook("getCdmaEriTextForSubscriber", RewritePkgHook.LAST));

            // Network type
            hooks.put("getNetworkTypeForSubscriber",
                    new RewritePkgHook("getNetworkTypeForSubscriber", RewritePkgHook.LAST));
            hooks.put("getDataNetworkType",
                    new RewritePkgHook("getDataNetworkType", RewritePkgHook.FIRST));
            hooks.put("getDataNetworkTypeForSubscriber",
                    new RewritePkgHook("getDataNetworkTypeForSubscriber", RewritePkgHook.LAST));
            hooks.put("getVoiceNetworkTypeForSubscriber",
                    new RewritePkgHook("getVoiceNetworkTypeForSubscriber", RewritePkgHook.LAST));
            hooks.put("getLteOnCdmaMode",
                    new RewritePkgHook("getLteOnCdmaMode", RewritePkgHook.FIRST));
            hooks.put("getLteOnCdmaModeForSubscriber",
                    new RewritePkgHook("getLteOnCdmaModeForSubscriber", RewritePkgHook.LAST));
            hooks.put("getPcscfAddress",
                    new RewritePkgHook("getPcscfAddress", RewritePkgHook.LAST));
            hooks.put("getMergedSubscriberIds",
                    new RewritePkgHook("getMergedSubscriberIds", RewritePkgHook.FIRST));
            hooks.put("getRadioAccessFamily",
                    new RewritePkgHook("getRadioAccessFamily", RewritePkgHook.LAST));

            // Misc package-scoped queries
            hooks.put("isVideoCallingEnabled",
                    new RewritePkgHook("isVideoCallingEnabled", RewritePkgHook.FIRST));
            hooks.put("getDeviceSoftwareVersionForSlot",
                    new RewritePkgHook("getDeviceSoftwareVersionForSlot", RewritePkgHook.FIRST));
            hooks.put("getServiceStateForSubscriber",
                    new RewritePkgHook("getServiceStateForSubscriber", RewritePkgHook.FIRST));

            // Visual voicemail
            hooks.put("getVisualVoicemailPackageName",
                    new RewritePkgHook("getVisualVoicemailPackageName", RewritePkgHook.FIRST));
            hooks.put("enableVisualVoicemailSmsFilter",
                    new RewritePkgHook("enableVisualVoicemailSmsFilter", RewritePkgHook.FIRST));
            hooks.put("disableVisualVoicemailSmsFilter",
                    new RewritePkgHook("disableVisualVoicemailSmsFilter", RewritePkgHook.FIRST));
            hooks.put("getVisualVoicemailSmsFilterSettings",
                    new RewritePkgHook("getVisualVoicemailSmsFilterSettings",
                            RewritePkgHook.FIRST));
            hooks.put("sendVisualVoicemailSmsForSubscriber",
                    new RewritePkgHook("sendVisualVoicemailSmsForSubscriber",
                            RewritePkgHook.FIRST));
            hooks.put("getVoiceActivationState",
                    new RewritePkgHook("getVoiceActivationState", RewritePkgHook.FIRST));
            hooks.put("getDataActivationState",
                    new RewritePkgHook("getDataActivationState", RewritePkgHook.FIRST));
            hooks.put("sendDialerSpecialCode",
                    new RewritePkgHook("sendDialerSpecialCode", RewritePkgHook.FIRST));

            if (BuildCompat.isOreo()) {
                hooks.put("setVoicemailVibrationEnabled",
                        new RewritePkgHook("setVoicemailVibrationEnabled", RewritePkgHook.FIRST));
                hooks.put("setVoicemailRingtoneUri",
                        new RewritePkgHook("setVoicemailRingtoneUri", RewritePkgHook.FIRST));
            }

            // Call state
            hooks.put("isRadioOn", new RewritePkgHook("isRadioOn", RewritePkgHook.FIRST));
            hooks.put("isRadioOnForSubscriber",
                    new RewritePkgHook("isRadioOnForSubscriber", RewritePkgHook.LAST));
            hooks.put("getClientRequestStats",
                    new RewritePkgHook("getClientRequestStats", RewritePkgHook.FIRST));

            // systemApi that needs privileged permissions
            hooks.put("getVisualVoicemailSettings", new ConstantHook(null, true));
            // 旧代码 hook 的是 setDataEnabled(int, boolean)；Android 12+ 的 ITelephony 里已没有
            // 这个方法，改由 void setDataEnabledForReason(int, int, boolean) 承担。保留旧语义：
            // 不碰真实服务、直接当成功（void 必须声明 returnsNullResult）。
            hooks.put("setDataEnabledForReason", new ConstantHook(null, true));
            hooks.put("getDataEnabled", new ConstantHook(Boolean.FALSE));

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // 注册期异常会打断 HookManager.init() 后续所有服务，必须降级。
            Log.e(TAG, "unable to register telephony hooks", t);
        }
    }

    /** 固定返回值；{@code interceptNull} 用于「正确答案就是 null」或 void 方法。 */
    static final class ConstantHook extends BinderMethodHook {
        private final Object result;
        private final boolean interceptNull;

        ConstantHook(Object result) {
            this(result, false);
        }

        ConstantHook(Object result, boolean interceptNull) {
            this.result = result;
            this.interceptNull = interceptNull;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            return result;
        }

        @Override
        protected boolean returnsNullResult() {
            return interceptNull;
        }
    }

    /**
     * 改写 callingPackage 后问真实服务。
     *
     * <p>旧实现是「改 args 再 method.invoke(who, args)」。native 拦截下改副本不影响转发，所以
     * 必须自己用改写后的参数再调一次真实 ITelephony（{@link NativeCalls}）。没找到可改写的
     * 包名时不认领（返回 null），让 native 原样转发。</p>
     *
     * <p>{@code beforeHook} 返回 null 有两种来源：「真的没改写、交给转发」和「已代问但真实结果
     * 就是 null（void / 返回 null）」。后者必须认领，否则 native 会把<b>原始参数</b>再转发一遍，
     * 改写白做、void 方法还会被执行两次。用 ThreadLocal 区分（dispatch 里 beforeHook 与
     * returnsNullResult 同线程紧邻调用）。</p>
     */
    static final class RewritePkgHook extends BinderMethodHook {
        /** 换第一个「装着」的包名参数（对应旧 ReplaceCallingPkgMethodHook）。 */
        static final int FIRST = 1;
        /** 换最后一个 String 参数（对应旧 ReplaceLastPkgMethodHook）。 */
        static final int LAST = 2;

        private final String methodName;
        private final int mode;
        private final ThreadLocal<Boolean> intercepted = new ThreadLocal<>();

        RewritePkgHook(String methodName, int mode) {
            this.methodName = methodName;
            this.mode = mode;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            intercepted.remove();
            final boolean rewritten;
            if (mode == FIRST) {
                rewritten = MethodParameterUtils.replaceFirstAppPkg(args) != null;
            } else {
                rewritten = MethodParameterUtils.replaceLastAppPkg(args) != null;
            }
            if (!rewritten) {
                // 没有可改写的包名：不认领，原样转发。
                return null;
            }
            final Object result = NativeCalls.callQuietly(SERVICE, methodName, args);
            if (result == null) {
                // void 方法或真实结果就是 null：已经代问过，必须认领，避免重复执行。
                intercepted.set(Boolean.TRUE);
                return null;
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
