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
package xin.micro.blackbox.client.hook.proxies.audio;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.ConstantHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.ReplacePkgHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/** IAudioService: rewrites calling package for volume/focus; hides the device-global mic mute state. */
public final class AudioManagerStub {
    private static final String TAG = "AudioManagerStub";
    private static final String DESCRIPTOR = "android.media.IAudioService";
    private static final String SERVICE = "audio";

    private AudioManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; audio hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("adjustSuggestedStreamVolume",
                    new ReplacePkgHook(SERVICE, "adjustSuggestedStreamVolume", ReplacePkgHook.LAST));
            hooks.put("adjustStreamVolume",
                    new ReplacePkgHook(SERVICE, "adjustStreamVolume", ReplacePkgHook.LAST));
            hooks.put("setStreamVolume",
                    new ReplacePkgHook(SERVICE, "setStreamVolume", ReplacePkgHook.LAST));

            // mic mute is device-global: queries answer "not muted", setters are cleared
            hooks.put("isMicrophoneMuted", new ConstantHook(Boolean.FALSE));
            hooks.put("setMicrophoneMute", new SetMicrophoneMuteHook());

            hooks.put("setRingerModeExternal",
                    new ReplacePkgHook(SERVICE, "setRingerModeExternal", ReplacePkgHook.LAST));
            hooks.put("setRingerModeInternal",
                    new ReplacePkgHook(SERVICE, "setRingerModeInternal", ReplacePkgHook.LAST));
            hooks.put("setMode", new ReplacePkgHook(SERVICE, "setMode", ReplacePkgHook.LAST));
            hooks.put("avrcpSupportsAbsoluteVolume",
                    new ReplacePkgHook(SERVICE, "avrcpSupportsAbsoluteVolume", ReplacePkgHook.LAST));
            hooks.put("abandonAudioFocus",
                    new ReplacePkgHook(SERVICE, "abandonAudioFocus", ReplacePkgHook.LAST));
            hooks.put("requestAudioFocus",
                    new ReplacePkgHook(SERVICE, "requestAudioFocus", ReplacePkgHook.LAST));
            hooks.put("setWiredDeviceConnectionState",
                    new ReplacePkgHook(SERVICE, "setWiredDeviceConnectionState", ReplacePkgHook.LAST));
            hooks.put("setSpeakerphoneOn",
                    new ReplacePkgHook(SERVICE, "setSpeakerphoneOn", ReplacePkgHook.LAST));
            hooks.put("setBluetoothScoOn",
                    new ReplacePkgHook(SERVICE, "setBluetoothScoOn", ReplacePkgHook.LAST));
            hooks.put("stopBluetoothSco",
                    new ReplacePkgHook(SERVICE, "stopBluetoothSco", ReplacePkgHook.LAST));
            hooks.put("startBluetoothSco",
                    new ReplacePkgHook(SERVICE, "startBluetoothSco", ReplacePkgHook.LAST));
            hooks.put("disableSafeMediaVolume",
                    new ReplacePkgHook(SERVICE, "disableSafeMediaVolume", ReplacePkgHook.LAST));
            hooks.put("unregisterAudioFocusClient",
                    new ReplacePkgHook(SERVICE, "unregisterAudioFocusClient", ReplacePkgHook.LAST));

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register audio hooks", t);
        }
    }

    /** setMicrophoneMute: clears the mute flag, rewrites calling package, asks the real service. */
    static final class SetMicrophoneMuteHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof Boolean) {
                args[0] = Boolean.FALSE;
            }
            MethodParameterUtils.replaceLastAppPkg(args);
            return NativeCalls.callQuietly(SERVICE, "setMicrophoneMute", args);
        }

        @Override
        protected boolean returnsNullResult() {
            // void method: always claimed
            return true;
        }
    }
}
