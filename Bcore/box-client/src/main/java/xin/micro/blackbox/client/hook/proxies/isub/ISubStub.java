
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
package xin.micro.blackbox.client.hook.proxies.isub;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.ReplacePkgHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/** ISub: rewrites calling package so only host-bound subscriptions are visible. */
public final class ISubStub {
    private static final String TAG = "ISubStub";
    private static final String DESCRIPTOR = "com.android.internal.telephony.ISub";
    private static final String SERVICE = "isub";

    private ISubStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; subscription hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("getAllSubInfoList", new ReplacePkgHook(SERVICE, "getAllSubInfoList",
                    ReplacePkgHook.FIRST));
            hooks.put("getAllSubInfoCount", new ReplacePkgHook(SERVICE, "getAllSubInfoCount",
                    ReplacePkgHook.FIRST));
            hooks.put("getActiveSubscriptionInfo", new ReplacePkgHook(SERVICE, "getActiveSubscriptionInfo",
                    ReplacePkgHook.LAST));
            hooks.put("getActiveSubscriptionInfoForIccId",
                    new ReplacePkgHook(SERVICE, "getActiveSubscriptionInfoForIccId", ReplacePkgHook.LAST));
            hooks.put("getActiveSubscriptionInfoForSimSlotIndex",
                    new ReplacePkgHook(SERVICE, "getActiveSubscriptionInfoForSimSlotIndex",
                            ReplacePkgHook.LAST));
            hooks.put("getActiveSubscriptionInfoList",
                    new QuietForwardHook("getActiveSubscriptionInfoList"));
            hooks.put("getActiveSubInfoCount", new ReplacePkgHook(SERVICE, "getActiveSubInfoCount",
                    ReplacePkgHook.LAST));
            hooks.put("getSubscriptionProperty", new ReplacePkgHook(SERVICE, "getSubscriptionProperty",
                    ReplacePkgHook.LAST));

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register subscription hooks", t);
        }
    }

    /** Forwards unchanged; real-service exceptions become null (old StaticMethodHook semantics). */
    static final class QuietForwardHook extends BinderMethodHook {
        private final String methodName;

        QuietForwardHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            return NativeCalls.callQuietly(SERVICE, methodName, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
