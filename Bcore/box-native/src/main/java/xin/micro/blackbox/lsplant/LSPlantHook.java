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
package xin.micro.blackbox.lsplant;

import androidx.annotation.Keep;

import java.lang.reflect.Constructor;
import java.lang.reflect.Member;
import java.lang.reflect.Method;

public final class LSPlantHook {
    private static final Method CALLBACK_METHOD;

    static {
        try {
            CALLBACK_METHOD =
                    HookCallbackBridge.class.getDeclaredMethod("callback", Object[].class);
        } catch (NoSuchMethodException e) {
            throw new ExceptionInInitializerError(e);
        }
    }

    private LSPlantHook() {
    }

    public static HookHandle hookMethod(Method method, HookCallback callback) {
        return hook(method, callback);
    }

    public static HookHandle hookConstructor(Constructor<?> constructor, HookCallback callback) {
        return hook(constructor, callback);
    }

    public static HookHandle hookMethod(Constructor<?> constructor, HookCallback callback) {
        return hook(constructor, callback);
    }

    private static HookHandle hook(Member target, HookCallback callback) {
        checkTarget(target);
        if (callback == null) {
            throw new NullPointerException("callback == null");
        }

        HookHandle handle = new HookHandle(target, null);
        HookCallbackBridge bridge = new HookCallbackBridge(callback, handle);
        Object backup;
        try {
            backup = native_hookMethod(target, bridge, CALLBACK_METHOD);
        } catch (RuntimeException | Error error) {
            handle.setBackupMethod(null);
            throw error;
        }
        if (backup == null) {
            handle.setBackupMethod(null);
            throw new IllegalStateException("LSPlant hook failed: " + target);
        }
        handle.setBackupMethod(backup);
        return handle;
    }

    public static boolean isHooked(Method method) {
        return isHooked((Member) method);
    }

    public static boolean isHooked(Constructor<?> constructor) {
        return isHooked((Member) constructor);
    }

    public static boolean unhookMethod(Method method) {
        return unhook((Member) method);
    }

    public static boolean unhookConstructor(Constructor<?> constructor) {
        return unhook((Member) constructor);
    }

    static boolean isHooked(Member target) {
        checkTarget(target);
        return native_isHooked(target);
    }

    static boolean unhook(Member target) {
        checkTarget(target);
        return native_unhookMethod(target);
    }

    private static void checkTarget(Member target) {
        if (target == null) {
            throw new NullPointerException("target == null");
        }
        if (!(target instanceof Method) && !(target instanceof Constructor)) {
            throw new IllegalArgumentException("target must be Method or Constructor: " + target);
        }
    }

    @Keep
    private static native Object native_hookMethod(Object target, Object hooker, Method callback);

    @Keep
    private static native boolean native_unhookMethod(Object target);

    @Keep
    private static native boolean native_isHooked(Object target);
}
