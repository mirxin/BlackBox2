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
package xin.micro.blackbox.client.hook.proxies.os;

import android.os.Bundle;
import android.util.Log;

import java.lang.reflect.Constructor;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.Collections;
import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.ConstantHook;
import xin.micro.blackbox.client.hook.HookUtils;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.ReplaceFirstPkgHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/** IUserManager: single-user model; profile and user mutations are truncated. */
public final class UserManagerStub {

    private static final String TAG = "UserManagerStub";
    private static final String DESCRIPTOR = "android.os.IUserManager";
    private static final String SERVICE = "user";
    private static volatile Constructor<?> userInfoCtor;
    private static volatile int flagPrimary = -1;

    private UserManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; user hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();

            for (String name : new String[]{
                    "setApplicationRestrictions",
                    "getApplicationRestrictions",
                    "getApplicationRestrictionsForUser"}) {
                put(hooks, interfaceClass, name, new ReplaceFirstPkgHook(SERVICE, name));
            }

            put(hooks, interfaceClass, "getUserInfo", new ConstantHook(singleUser()));
            put(hooks, interfaceClass, "getUsers",
                    new ConstantHook(Collections.singletonList(singleUser())));
            put(hooks, interfaceClass, "getProfiles", new ConstantHook(Collections.emptyList()));
            put(hooks, interfaceClass, "getUserRestrictions", new ConstantHook(new Bundle()));

            // both old and new AIDL names; put() skips those absent on this ROM
            for (String name : new String[]{
                    "getProfileParent",
                    "getUserIcon",
                    "getDefaultGuestRestrictions",
                    "createUser",
                    "createUserWithThrow",
                    "createProfileForUser",
                    "createProfileForUserWithThrow",
                    "createProfileForUserEvenWhenDisallowedWithThrow",
                    "removeUser",
                    "removeUserEvenWhenDisallowed",
                    "removeUserOrSetEphemeral",
                    "removeRestrictions",
                    "setDefaultGuestRestrictions",
                    "markGuestForDeletion"}) {
                final Method method = HookUtils.findMethod(interfaceClass, name);
                if (method == null) {
                    Log.i(TAG, DESCRIPTOR + " has no " + name + " on this ROM, skip");
                    continue;
                }
                hooks.put(name, new ConstantHook(defaultValue(method.getReturnType()), true));
            }

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register user hooks", t);
        }
    }

    private static void put(Map<String, BinderMethodHook> hooks, Class<?> interfaceClass,
                            String name, BinderMethodHook hook) {
        if (HookUtils.findMethod(interfaceClass, name) == null) {
            Log.i(TAG, DESCRIPTOR + " has no " + name + " on this ROM, skip");
            return;
        }
        hooks.put(name, hook);
    }

    /** Truncated value derived from the declared return type ("absent / failed"). */
    private static Object defaultValue(Class<?> type) {
        if (type == boolean.class) {
            return Boolean.FALSE;
        }
        if (type == int.class) {
            return 0;
        }
        if (type == long.class) {
            return 0L;
        }
        return null;
    }

    /** UserInfo(0, "Admin", FLAG_PRIMARY); constructor and FLAG_PRIMARY are hidden API. */
    private static Object singleUser() {
        try {
            if (userInfoCtor == null) {
                Class<?> type = Class.forName("android.content.pm.UserInfo");
                Constructor<?> ctor = type.getDeclaredConstructor(
                        int.class, String.class, int.class);
                ctor.setAccessible(true);
                userInfoCtor = ctor;
            }
            return userInfoCtor.newInstance(0, "Admin", primaryFlag());
        } catch (Throwable t) {
            Log.w(TAG, "unable to build UserInfo", t);
            return null;
        }
    }

    private static int primaryFlag() {
        int cached = flagPrimary;
        if (cached >= 0) {
            return cached;
        }
        int value = 1;
        try {
            Field field = Class.forName("android.content.pm.UserInfo").getField("FLAG_PRIMARY");
            value = field.getInt(null);
        } catch (Throwable ignored) {
            // FLAG_PRIMARY is @hide; literal 1 matches AOSP
        }
        flagPrimary = value;
        return value;
    }
}
