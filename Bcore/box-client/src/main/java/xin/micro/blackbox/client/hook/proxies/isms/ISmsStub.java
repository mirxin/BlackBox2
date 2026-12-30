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
package xin.micro.blackbox.client.hook.proxies.isms;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/** ISms: rewrites argument 1 (callingPackage) and asks the real service. */
public final class ISmsStub {
    private static final String TAG = "ISmsStub";
    private static final String DESCRIPTOR = "com.android.internal.telephony.ISms";
    private static final String SERVICE = "isms";

    private ISmsStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; sms hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("getAllMessagesFromIccEfForSubscriber",
                    new ReplaceIndexPkgHook("getAllMessagesFromIccEfForSubscriber"));
            hooks.put("updateMessageOnIccEfForSubscriber",
                    new ReplaceIndexPkgHook("updateMessageOnIccEfForSubscriber"));
            hooks.put("copyMessageToIccEfForSubscriber",
                    new ReplaceIndexPkgHook("copyMessageToIccEfForSubscriber"));
            hooks.put("sendDataForSubscriber",
                    new ReplaceIndexPkgHook("sendDataForSubscriber"));
            hooks.put("sendTextForSubscriber",
                    new ReplaceIndexPkgHook("sendTextForSubscriber"));
            hooks.put("sendMultipartTextForSubscriber",
                    new ReplaceIndexPkgHook("sendMultipartTextForSubscriber"));
            hooks.put("sendStoredText", new ReplaceIndexPkgHook("sendStoredText"));
            hooks.put("sendStoredMultipartText",
                    new ReplaceIndexPkgHook("sendStoredMultipartText"));

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register sms hooks", t);
        }
    }

    /** Replaces argument 1 (callingPackage) and asks the real service; unclaimed on mismatch. */
    static final class ReplaceIndexPkgHook extends BinderMethodHook {
        private static final int INDEX = 1;

        private final String methodName;
        private final ThreadLocal<Boolean> intercepted = new ThreadLocal<>();

        ReplaceIndexPkgHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            intercepted.remove();
            if (args == null || args.length <= INDEX || !(args[INDEX] instanceof String)) {
                return null;
            }
            args[INDEX] = ClientCore.getInstance().getHostPackageName();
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
