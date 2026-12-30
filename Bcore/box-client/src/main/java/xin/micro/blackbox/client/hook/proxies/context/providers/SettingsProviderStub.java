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

import android.os.Bundle;
import android.os.IInterface;
import android.os.Process;

import java.lang.reflect.Field;
import java.util.Collections;
import java.util.HashMap;
import java.util.Map;

import mirror.android.providers.Settings;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.ClientCore;

/**
 * Virtual settings storage: ProviderCallBridge intercepts SettingsProvider call commands in
 * settings mode; unhandled commands are forwarded to the real provider.
 */
public final class SettingsProviderStub {

    // SettingsProvider call protocol keys (android.provider.Settings CALL_METHOD_*).
    private static final String KEY_VALUE = "value";
    private static final String KEY_USER = "_user";
    private static final String KEY_FLAGS = "_flags";
    private static final String KEY_SET_ALL_RESULT = "config_set_all_return";
    private static final int SET_ALL_RESULT_SUCCESS = 1;

    // Guest apps lack WRITE_SETTINGS, so keep writes inside the container.
    private static final Map<String, String> virtualSettings =
            Collections.synchronizedMap(new HashMap<String, String>());

    private SettingsProviderStub() {
    }

    /** Returns the raw provider on wrapping failure. */
    public static IInterface wrap(IInterface provider, String hostPackageName) {
        return ProviderCallBridge.wrap(provider, hostPackageName, true);
    }

    private static boolean isSettingsCommand(String value) {
        return value.startsWith("GET_") || value.startsWith("PUT_")
                || value.startsWith("DELETE_") || value.startsWith("SET_ALL_")
                || value.startsWith("RESET_") || value.startsWith("LIST_");
    }

    private static String namespaceOf(String command) {
        int index = command.indexOf('_');
        return index < 0 ? command : command.substring(index + 1);
    }

    // Key includes guest app scope, namespace, user and name for cross-app isolation.
    private static String storeKey(String namespace, String name, int userId) {
        return getScope() + "|" + namespace + "|" + userId + "|" + name;
    }

    private static String getScope() {
        try {
            String pkg = BClient.getVPackageName();
            if (pkg != null) {
                return pkg;
            }
        } catch (Throwable ignored) {
            // Fall back to host/pid scope.
        }
        try {
            return ClientCore.getInstance().getHostPackageName() + ":" + Process.myPid();
        } catch (Throwable ignored) {
            return "unknown:" + Process.myPid();
        }
    }

    /** Returns the handled Bundle, or null to forward to the real provider. */
    static Bundle handleCall(String method, String name, Bundle extras) {
        if (method == null || !isSettingsCommand(method)) {
            return null;
        }
        final String command = method;
        final String namespace = namespaceOf(command);
        final int userId = extras != null ? extras.getInt(KEY_USER, BClient.getUserId())
                : BClient.getUserId();

        // SET_ALL_config (Android 14+).
        if ("SET_ALL_config".equals(command)) {
            applySetAllConfig(extras, userId);
            Bundle result = new Bundle();
            result.putInt(KEY_SET_ALL_RESULT, SET_ALL_RESULT_SUCCESS);
            return result;
        }

        if (command.startsWith("PUT_")) {
            if (name != null) {
                virtualSettings.put(storeKey(namespace, name, userId),
                        extras != null ? extras.getString(KEY_VALUE) : null);
                invalidateSettingCache(namespace, name);
            }
            return new Bundle();
        }

        if (command.startsWith("DELETE_")) {
            if (name != null) {
                virtualSettings.remove(storeKey(namespace, name, userId));
                invalidateSettingCache(namespace, name);
            }
            return new Bundle();
        }

        if (command.startsWith("GET_")) {
            if (name != null) {
                String key = storeKey(namespace, name, userId);
                if (virtualSettings.containsKey(key)) {
                    Bundle result = new Bundle();
                    result.putString(KEY_VALUE, virtualSettings.get(key));
                    return result;
                }
            }
            return null;
        }

        return null;
    }

    @SuppressWarnings("unchecked")
    private static void applySetAllConfig(Bundle extras, int userId) {
        if (extras == null) {
            return;
        }
        Object flags = extras.getSerializable(KEY_FLAGS);
        if (!(flags instanceof Map)) {
            return;
        }
        for (Map.Entry<String, String> entry : ((Map<String, String>) flags).entrySet()) {
            String compositeName = entry.getKey();
            if (compositeName == null) {
                continue;
            }
            virtualSettings.put(storeKey("config", compositeName, userId), entry.getValue());
            invalidateSettingCache("config", compositeName);
        }
    }

    // Clear NameValueCache entry; cached null/old value would otherwise hide the virtual write.
    private static void invalidateSettingCache(String namespace, String name) {
        if (name == null) {
            return;
        }
        try {
            Object cache = null;
            if ("system".equals(namespace)) {
                cache = Settings.System.sNameValueCache.get();
            } else if ("secure".equals(namespace)) {
                cache = Settings.Secure.sNameValueCache.get();
            } else if ("global".equals(namespace)) {
                cache = Settings.Global.sNameValueCache.get();
            }
            if (cache == null) {
                return;
            }
            Field valuesField = cache.getClass().getDeclaredField("mValues");
            valuesField.setAccessible(true);
            Object values = valuesField.get(cache);
            if (values instanceof Map) {
                ((Map<?, ?>) values).remove(name);
            }
        } catch (Throwable ignored) {
            // NameValueCache fields differ across Android versions.
        }
    }
}
