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
package xin.micro.blackbox.client.hook.proxies.telephony;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.hook.ConstantHook;
import xin.micro.blackbox.client.hook.ReplacePkgHook;
import xin.micro.blackbox.utils.compat.BuildCompat;

// ITelephony hooks: blank device ids, callingPackage rewrites forwarded to the real service.
public final class TelephonyManagerStub {
    private static final String TAG = "TelephonyManagerStub";
    private static final String DESCRIPTOR = "com.android.internal.telephony.ITelephony";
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

            hooks.put("getDeviceId", new ConstantHook(""));
            hooks.put("getImeiForSlot", new ConstantHook(""));
            hooks.put("getMeidForSlot", new ConstantHook(""));
            hooks.put("isUserDataEnabled", new ConstantHook(Boolean.TRUE));

            hooks.put("getLine1NumberForDisplay",
                    new ReplacePkgHook(SERVICE, "getLine1NumberForDisplay", ReplacePkgHook.LAST));
            hooks.put("getLine1AlphaTagForDisplay",
                    new ReplacePkgHook(SERVICE, "getLine1AlphaTagForDisplay", ReplacePkgHook.LAST));

            hooks.put("call", new ReplacePkgHook(SERVICE, "call", ReplacePkgHook.FIRST));

            hooks.put("getCdmaEriIconIndex",
                    new ReplacePkgHook(SERVICE, "getCdmaEriIconIndex", ReplacePkgHook.LAST));
            hooks.put("getCdmaEriIconIndexForSubscriber",
                    new ReplacePkgHook(SERVICE, "getCdmaEriIconIndexForSubscriber", ReplacePkgHook.LAST));
            hooks.put("getCdmaEriIconMode",
                    new ReplacePkgHook(SERVICE, "getCdmaEriIconMode", ReplacePkgHook.FIRST));
            hooks.put("getCdmaEriIconModeForSubscriber",
                    new ReplacePkgHook(SERVICE, "getCdmaEriIconModeForSubscriber", ReplacePkgHook.LAST));
            hooks.put("getCdmaEriText",
                    new ReplacePkgHook(SERVICE, "getCdmaEriText", ReplacePkgHook.FIRST));
            hooks.put("getCdmaEriTextForSubscriber",
                    new ReplacePkgHook(SERVICE, "getCdmaEriTextForSubscriber", ReplacePkgHook.LAST));

            hooks.put("getNetworkTypeForSubscriber",
                    new ReplacePkgHook(SERVICE, "getNetworkTypeForSubscriber", ReplacePkgHook.LAST));
            hooks.put("getDataNetworkType",
                    new ReplacePkgHook(SERVICE, "getDataNetworkType", ReplacePkgHook.FIRST));
            hooks.put("getDataNetworkTypeForSubscriber",
                    new ReplacePkgHook(SERVICE, "getDataNetworkTypeForSubscriber", ReplacePkgHook.LAST));
            hooks.put("getVoiceNetworkTypeForSubscriber",
                    new ReplacePkgHook(SERVICE, "getVoiceNetworkTypeForSubscriber", ReplacePkgHook.LAST));
            hooks.put("getLteOnCdmaMode",
                    new ReplacePkgHook(SERVICE, "getLteOnCdmaMode", ReplacePkgHook.FIRST));
            hooks.put("getLteOnCdmaModeForSubscriber",
                    new ReplacePkgHook(SERVICE, "getLteOnCdmaModeForSubscriber", ReplacePkgHook.LAST));
            hooks.put("getPcscfAddress",
                    new ReplacePkgHook(SERVICE, "getPcscfAddress", ReplacePkgHook.LAST));
            hooks.put("getMergedSubscriberIds",
                    new ReplacePkgHook(SERVICE, "getMergedSubscriberIds", ReplacePkgHook.FIRST));
            hooks.put("getRadioAccessFamily",
                    new ReplacePkgHook(SERVICE, "getRadioAccessFamily", ReplacePkgHook.LAST));

            hooks.put("isVideoCallingEnabled",
                    new ReplacePkgHook(SERVICE, "isVideoCallingEnabled", ReplacePkgHook.FIRST));
            hooks.put("getDeviceSoftwareVersionForSlot",
                    new ReplacePkgHook(SERVICE, "getDeviceSoftwareVersionForSlot", ReplacePkgHook.FIRST));
            hooks.put("getServiceStateForSubscriber",
                    new ReplacePkgHook(SERVICE, "getServiceStateForSubscriber", ReplacePkgHook.FIRST));

            hooks.put("getVisualVoicemailPackageName",
                    new ReplacePkgHook(SERVICE, "getVisualVoicemailPackageName", ReplacePkgHook.FIRST));
            hooks.put("enableVisualVoicemailSmsFilter",
                    new ReplacePkgHook(SERVICE, "enableVisualVoicemailSmsFilter", ReplacePkgHook.FIRST));
            hooks.put("disableVisualVoicemailSmsFilter",
                    new ReplacePkgHook(SERVICE, "disableVisualVoicemailSmsFilter", ReplacePkgHook.FIRST));
            hooks.put("getVisualVoicemailSmsFilterSettings",
                    new ReplacePkgHook(SERVICE, "getVisualVoicemailSmsFilterSettings", ReplacePkgHook.FIRST));
            hooks.put("sendVisualVoicemailSmsForSubscriber",
                    new ReplacePkgHook(SERVICE, "sendVisualVoicemailSmsForSubscriber", ReplacePkgHook.FIRST));
            hooks.put("getVoiceActivationState",
                    new ReplacePkgHook(SERVICE, "getVoiceActivationState", ReplacePkgHook.FIRST));
            hooks.put("getDataActivationState",
                    new ReplacePkgHook(SERVICE, "getDataActivationState", ReplacePkgHook.FIRST));
            hooks.put("sendDialerSpecialCode",
                    new ReplacePkgHook(SERVICE, "sendDialerSpecialCode", ReplacePkgHook.FIRST));

            if (BuildCompat.isOreo()) {
                hooks.put("setVoicemailVibrationEnabled",
                        new ReplacePkgHook(SERVICE, "setVoicemailVibrationEnabled", ReplacePkgHook.FIRST));
                hooks.put("setVoicemailRingtoneUri",
                        new ReplacePkgHook(SERVICE, "setVoicemailRingtoneUri", ReplacePkgHook.FIRST));
            }

            hooks.put("isRadioOn", new ReplacePkgHook(SERVICE, "isRadioOn", ReplacePkgHook.FIRST));
            hooks.put("isRadioOnForSubscriber",
                    new ReplacePkgHook(SERVICE, "isRadioOnForSubscriber", ReplacePkgHook.LAST));
            hooks.put("getClientRequestStats",
                    new ReplacePkgHook(SERVICE, "getClientRequestStats", ReplacePkgHook.FIRST));

            // SystemApi / privileged calls are answered with null instead of hitting the real service.
            hooks.put("getVisualVoicemailSettings", new ConstantHook(null, true));
            hooks.put("setDataEnabledForReason", new ConstantHook(null, true));
            hooks.put("getDataEnabled", new ConstantHook(Boolean.FALSE));

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // Registration must not break HookManager.init().
            Log.e(TAG, "unable to register telephony hooks", t);
        }
    }

}
