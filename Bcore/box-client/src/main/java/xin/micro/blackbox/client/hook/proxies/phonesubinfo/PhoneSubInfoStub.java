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
package xin.micro.blackbox.client.hook.proxies.phonesubinfo;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.config.DeviceConfig;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.ReplacePkgHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/** IPhoneSubInfo: rewrites calling package; hardware identifiers are blanked or faked. */
public final class PhoneSubInfoStub {
    private static final String TAG = "PhoneSubInfoStub";
    private static final String DESCRIPTOR = "com.android.internal.telephony.IPhoneSubInfo";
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
            // hardware identifiers are truncated instead of forwarded to the real service
            hooks.put("getDeviceId", new EmptyIdentifierHook(false));
            hooks.put("getDeviceIdForPhone", new EmptyIdentifierHook(false));
            hooks.put("getImeiForSubscriber", new EmptyIdentifierHook(false));
            hooks.put("getIccSerialNumber", new EmptyIdentifierHook(true));
            hooks.put("getIccSerialNumberForSubscriber", new EmptyIdentifierHook(true));

            hooks.put("getNaiForSubscriber", new ReplacePkgHook(SERVICE, "getNaiForSubscriber",
                    ReplacePkgHook.LAST));
            hooks.put("getDeviceSvn", new ReplacePkgHook(SERVICE, "getDeviceSvn", ReplacePkgHook.FIRST));
            hooks.put("getDeviceSvnUsingSubId",
                    new ReplacePkgHook(SERVICE, "getDeviceSvnUsingSubId", ReplacePkgHook.LAST));

            // IMSI is a hardware identifier; never forward the host's subscriber id
            hooks.put("getSubscriberId", new SubscriberIdHook());
            hooks.put("getSubscriberIdForSubscriber", new SubscriberIdHook());

            hooks.put("getGroupIdLevel1ForSubscriber",
                    new ReplacePkgHook(SERVICE, "getGroupIdLevel1ForSubscriber", ReplacePkgHook.LAST));
            hooks.put("getLine1AlphaTag", new ReplacePkgHook(SERVICE, "getLine1AlphaTag",
                    ReplacePkgHook.FIRST));
            hooks.put("getLine1AlphaTagForSubscriber",
                    new ReplacePkgHook(SERVICE, "getLine1AlphaTagForSubscriber", ReplacePkgHook.LAST));
            hooks.put("getMsisdn", new ReplacePkgHook(SERVICE, "getMsisdn", ReplacePkgHook.FIRST));
            hooks.put("getMsisdnForSubscriber",
                    new ReplacePkgHook(SERVICE, "getMsisdnForSubscriber", ReplacePkgHook.LAST));
            hooks.put("getVoiceMailNumber", new ReplacePkgHook(SERVICE, "getVoiceMailNumber",
                    ReplacePkgHook.FIRST));
            hooks.put("getVoiceMailNumberForSubscriber",
                    new ReplacePkgHook(SERVICE, "getVoiceMailNumberForSubscriber", ReplacePkgHook.LAST));
            hooks.put("getVoiceMailAlphaTag", new ReplacePkgHook(SERVICE, "getVoiceMailAlphaTag",
                    ReplacePkgHook.FIRST));
            hooks.put("getVoiceMailAlphaTagForSubscriber",
                    new ReplacePkgHook(SERVICE, "getVoiceMailAlphaTagForSubscriber", ReplacePkgHook.LAST));
            hooks.put("getLine1Number", new ReplacePkgHook(SERVICE, "getLine1Number", ReplacePkgHook.FIRST));
            hooks.put("getLine1NumberForSubscriber",
                    new ReplacePkgHook(SERVICE, "getLine1NumberForSubscriber", ReplacePkgHook.LAST));

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register phone-subscriber-info hooks", t);
        }
    }

    /** Configured fake device/ICC id, else blank; never asks the real service. */
    static final class EmptyIdentifierHook extends BinderMethodHook {
        private final boolean iccId;

        EmptyIdentifierHook(boolean iccId) {
            this.iccId = iccId;
        }

        @Override
        protected Object beforeHook(Object[] args) {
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

    /** Configured fake IMSI, else blank. */
    static final class SubscriberIdHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            DeviceConfig config = DeviceConfig.get();
            return config.hasSubscriberId() ? config.subscriberId : "";
        }
    }
}
