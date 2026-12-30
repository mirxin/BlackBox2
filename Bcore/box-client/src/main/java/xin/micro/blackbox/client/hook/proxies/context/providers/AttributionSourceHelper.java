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
package xin.micro.blackbox.client.hook.proxies.context.providers;

import android.os.Parcel;
import android.os.Parcelable;
import android.os.Process;

import java.lang.reflect.Constructor;
import java.lang.reflect.Field;
import java.lang.reflect.Method;

import xin.micro.blackbox.utils.Slog;

/**
 * Rewrites AttributionSource identity (uid/pid/packageName, recursively through next) for real
 * provider calls. Read via AttributionSourceState CREATOR + AttributionSource(state) to bypass
 * enforceCallingUidAndPid(), which fails in an in-process local binder call.
 */
final class AttributionSourceHelper {

    static final String ATTRIBUTION_SOURCE = "android.content.AttributionSource";
    private static final String TAG = "AttributionSourceHelper";
    private static Constructor<?> sourceCtor;
    private static Object stateCreator;
    private static Method createFromParcel;
    private static boolean initFailed;

    private AttributionSourceHelper() {
    }

    static Object readAttributionSource(Parcel data) throws Exception {
        ensureInit();
        Object state = createFromParcel.invoke(stateCreator, data);
        return sourceCtor.newInstance(state);
    }

    static void rewriteAttributionSource(Object source, String hostPackageName) {
        if (source == null) {
            return;
        }
        try {
            Field stateField = source.getClass().getDeclaredField("mAttributionSourceState");
            stateField.setAccessible(true);
            rewriteState(stateField.get(source), hostPackageName);
        } catch (Throwable t) {
            Slog.w(TAG, "unable to rewrite AttributionSource: " + t);
        }
    }

    private static void rewriteState(Object state, String hostPackageName) {
        if (state == null) {
            return;
        }
        if (state.getClass().isArray()) {
            for (Object item : (Object[]) state) {
                rewriteState(item, hostPackageName);
            }
            return;
        }
        try {
            // Real uid/pid required by the real provider's enforceCallingUid/Pid checks.
            Field uidField = state.getClass().getDeclaredField("uid");
            uidField.setAccessible(true);
            uidField.setInt(state, Process.myUid());

            Field pidField = state.getClass().getDeclaredField("pid");
            pidField.setAccessible(true);
            pidField.setInt(state, Process.myPid());

            if (hostPackageName != null) {
                Field pkgField = state.getClass().getDeclaredField("packageName");
                pkgField.setAccessible(true);
                pkgField.set(state, hostPackageName);
            }

            try {
                Field nextField = state.getClass().getDeclaredField("next");
                nextField.setAccessible(true);
                rewriteState(nextField.get(state), hostPackageName);
            } catch (NoSuchFieldException ignored) {
                // Older versions have no next field.
            }
        } catch (Throwable t) {
            Slog.w(TAG, "unable to rewrite AttributionSourceState: " + t);
        }
    }

    private static void ensureInit() throws Exception {
        if (sourceCtor != null && stateCreator != null && createFromParcel != null) {
            return;
        }
        if (initFailed) {
            throw new IllegalStateException("AttributionSource reflection unavailable");
        }
        try {
            Class<?> sourceClass = Class.forName(ATTRIBUTION_SOURCE);
            Class<?> stateClass = Class.forName(ATTRIBUTION_SOURCE + "State");
            sourceCtor = sourceClass.getConstructor(stateClass);
            stateCreator = stateClass.getField("CREATOR").get(null);
            createFromParcel = Parcelable.Creator.class.getMethod(
                    "createFromParcel", Parcel.class);
        } catch (Throwable t) {
            initFailed = true;
            throw new IllegalStateException("unable to resolve AttributionSource", t);
        }
    }
}
