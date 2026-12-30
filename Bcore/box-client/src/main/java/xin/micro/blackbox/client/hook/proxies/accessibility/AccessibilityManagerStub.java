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
package xin.micro.blackbox.client.hook.proxies.accessibility;

import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.server.user.BUserHandle;

/** IAccessibilityManager: rewrites the trailing userId argument to the guest's Android user. */
public final class AccessibilityManagerStub {
    private static final String TAG = "AccessibilityManagerStub";
    private static final String DESCRIPTOR = "android.view.accessibility.IAccessibilityManager";
    private static final String SERVICE = Context.ACCESSIBILITY_SERVICE;

    private AccessibilityManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; accessibility hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("interrupt", new ReplaceLastUserIdHook("interrupt"));
            hooks.put("sendAccessibilityEvent", new ReplaceLastUserIdHook("sendAccessibilityEvent"));
            hooks.put("addClient", new ReplaceLastUserIdHook("addClient"));
            hooks.put("getInstalledAccessibilityServiceList",
                    new ReplaceLastUserIdHook("getInstalledAccessibilityServiceList"));
            hooks.put("getEnabledAccessibilityServiceList",
                    new ReplaceLastUserIdHook("getEnabledAccessibilityServiceList"));
            hooks.put("addAccessibilityInteractionConnection",
                    new ReplaceLastUserIdHook("addAccessibilityInteractionConnection"));
            hooks.put("getWindowToken", new ReplaceLastUserIdHook("getWindowToken"));

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register accessibility hooks", t);
        }
    }

    private static int lastIntIndex(Object[] args) {
        if (args == null) {
            return -1;
        }
        for (int i = args.length - 1; i >= 0; i--) {
            if (args[i] instanceof Integer) {
                return i;
            }
        }
        return -1;
    }

    private static int virtualUserId() {
        try {
            final ApplicationInfo info = ClientCore.getInstance().getContext()
                    .getApplicationInfo();
            return info == null ? -1 : BUserHandle.getUserId(info.uid);
        } catch (Throwable t) {
            return -1;
        }
    }

    /** Replaces the last Integer argument (userId) and asks the real service. */
    static final class ReplaceLastUserIdHook extends BinderMethodHook {

        private final String methodName;

        ReplaceLastUserIdHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            final int index = lastIntIndex(args);
            if (index >= 0) {
                final int userId = virtualUserId();
                if (userId >= 0) {
                    args[index] = userId;
                }
            }
            return NativeCalls.callQuietly(SERVICE, methodName, args);
        }

        @Override
        protected boolean returnsNullResult() {
            // void methods in this table must claim null results
            return true;
        }
    }
}
