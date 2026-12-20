package xin.micro.blackbox.client.hook.proxies.telecom;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.ReplacePkgHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/** ITelecomService: rewrites calling package for call/voicemail/phone-account queries. */
public final class TelecomManagerStub {
    private static final String TAG = "TelecomManagerStub";
    private static final String DESCRIPTOR = "com.android.internal.telecom.ITelecomService";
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
            hooks.put("showInCallScreen",
                    new ReplacePkgHook(SERVICE, "showInCallScreen", ReplacePkgHook.FIRST));
            hooks.put("getDefaultOutgoingPhoneAccount",
                    new ReplacePkgHook(SERVICE, "getDefaultOutgoingPhoneAccount", ReplacePkgHook.FIRST));
            hooks.put("getCallCapablePhoneAccounts",
                    new ReplacePkgHook(SERVICE, "getCallCapablePhoneAccounts", ReplacePkgHook.FIRST));
            hooks.put("getSelfManagedPhoneAccounts",
                    new ReplacePkgHook(SERVICE, "getSelfManagedPhoneAccounts", ReplacePkgHook.FIRST));
            hooks.put("getPhoneAccountsSupportingScheme",
                    new ReplacePkgHook(SERVICE, "getPhoneAccountsSupportingScheme", ReplacePkgHook.FIRST));
            hooks.put("isVoiceMailNumber",
                    new ReplacePkgHook(SERVICE, "isVoiceMailNumber", ReplacePkgHook.FIRST));
            hooks.put("getVoiceMailNumber",
                    new ReplacePkgHook(SERVICE, "getVoiceMailNumber", ReplacePkgHook.FIRST));
            hooks.put("getLine1Number",
                    new ReplacePkgHook(SERVICE, "getLine1Number", ReplacePkgHook.FIRST));
            hooks.put("silenceRinger",
                    new ReplacePkgHook(SERVICE, "silenceRinger", ReplacePkgHook.FIRST));
            hooks.put("isInCall", new ReplacePkgHook(SERVICE, "isInCall", ReplacePkgHook.FIRST));
            hooks.put("isInManagedCall",
                    new ReplacePkgHook(SERVICE, "isInManagedCall", ReplacePkgHook.FIRST));
            hooks.put("isRinging", new ReplacePkgHook(SERVICE, "isRinging", ReplacePkgHook.FIRST));
            hooks.put("acceptRingingCall",
                    new ReplacePkgHook(SERVICE, "acceptRingingCall", ReplacePkgHook.FIRST));
            hooks.put("cancelMissedCallsNotification",
                    new ReplacePkgHook(SERVICE, "cancelMissedCallsNotification", ReplacePkgHook.FIRST));
            hooks.put("handlePinMmi",
                    new ReplacePkgHook(SERVICE, "handlePinMmi", ReplacePkgHook.FIRST));
            hooks.put("handlePinMmiForPhoneAccount",
                    new ReplacePkgHook(SERVICE, "handlePinMmiForPhoneAccount", ReplacePkgHook.FIRST));
            hooks.put("getAdnUriForPhoneAccount",
                    new ReplacePkgHook(SERVICE, "getAdnUriForPhoneAccount", ReplacePkgHook.FIRST));
            hooks.put("isTtySupported",
                    new ReplacePkgHook(SERVICE, "isTtySupported", ReplacePkgHook.FIRST));
            hooks.put("getCurrentTtyMode",
                    new ReplacePkgHook(SERVICE, "getCurrentTtyMode", ReplacePkgHook.FIRST));
            hooks.put("placeCall", new ReplacePkgHook(SERVICE, "placeCall", ReplacePkgHook.FIRST));

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register telecom hooks", t);
        }
    }
}
