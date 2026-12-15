package xin.micro.blackbox.client.hook.proxies.telecom;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.telecom.TelecomManagerStub}.
 *
 * <p>Telecom service. Rewrites the calling package for call/voicemail/phone-account queries.</p>
 */
public final class TelecomManagerStub {
    private static final String TAG = "TelecomManagerStub";
    /** AIDL 的 {@code DESCRIPTOR}。 */
    private static final String DESCRIPTOR = "com.android.internal.telecom.ITelecomService";
    /** ServiceManager 里的名字（{@code Context.TELECOM_SERVICE}）。 */
    private static final String SERVICE = "telecom";

    private TelecomManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; telecom hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("showInCallScreen", new ReplaceFirstPkgHook("showInCallScreen"));
            hooks.put("getDefaultOutgoingPhoneAccount",
                    new ReplaceFirstPkgHook("getDefaultOutgoingPhoneAccount"));
            hooks.put("getCallCapablePhoneAccounts",
                    new ReplaceFirstPkgHook("getCallCapablePhoneAccounts"));
            hooks.put("getSelfManagedPhoneAccounts",
                    new ReplaceFirstPkgHook("getSelfManagedPhoneAccounts"));
            hooks.put("getPhoneAccountsSupportingScheme",
                    new ReplaceFirstPkgHook("getPhoneAccountsSupportingScheme"));
            hooks.put("isVoiceMailNumber", new ReplaceFirstPkgHook("isVoiceMailNumber"));
            hooks.put("getVoiceMailNumber", new ReplaceFirstPkgHook("getVoiceMailNumber"));
            hooks.put("getLine1Number", new ReplaceFirstPkgHook("getLine1Number"));
            hooks.put("silenceRinger", new ReplaceFirstPkgHook("silenceRinger"));
            hooks.put("isInCall", new ReplaceFirstPkgHook("isInCall"));
            hooks.put("isInManagedCall", new ReplaceFirstPkgHook("isInManagedCall"));
            hooks.put("isRinging", new ReplaceFirstPkgHook("isRinging"));
            hooks.put("acceptRingingCall", new ReplaceFirstPkgHook("acceptRingingCall"));
            hooks.put("cancelMissedCallsNotification",
                    new ReplaceFirstPkgHook("cancelMissedCallsNotification"));
            hooks.put("handlePinMmi", new ReplaceFirstPkgHook("handlePinMmi"));
            hooks.put("handlePinMmiForPhoneAccount",
                    new ReplaceFirstPkgHook("handlePinMmiForPhoneAccount"));
            hooks.put("getAdnUriForPhoneAccount",
                    new ReplaceFirstPkgHook("getAdnUriForPhoneAccount"));
            hooks.put("isTtySupported", new ReplaceFirstPkgHook("isTtySupported"));
            hooks.put("getCurrentTtyMode", new ReplaceFirstPkgHook("getCurrentTtyMode"));
            hooks.put("placeCall", new ReplaceFirstPkgHook("placeCall"));

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register telecom hooks", t);
        }
    }

    /**
     * 旧 ReplaceCallingPkgMethodHook：换第一个「装着」的包名后问真实服务。
     *
     * <p>其中 {@code showInCallScreen} / {@code silenceRinger} / {@code acceptRingingCall} /
     * {@code cancelMissedCallsNotification} / {@code placeCall} 返回 void，改写成功必须认领
     * （ThreadLocal 标记），否则 native 会把原始参数再转发一遍。</p>
     */
    static final class ReplaceFirstPkgHook extends BinderMethodHook {
        private final String methodName;
        private final ThreadLocal<Boolean> intercepted = new ThreadLocal<>();

        ReplaceFirstPkgHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            intercepted.remove();
            if (MethodParameterUtils.replaceFirstAppPkg(args) == null) {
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
