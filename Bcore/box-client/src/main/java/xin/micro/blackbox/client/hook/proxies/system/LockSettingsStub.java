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
package xin.micro.blackbox.client.hook.proxies.system;

import android.os.IBinder;

import com.android.internal.widget.ILockSettings;

import java.util.Map;

import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.IInjectHook;
import xin.micro.blackbox.utils.Slog;

/** Installs an empty lock_settings service only when the ROM has none. */
public final class LockSettingsStub implements IInjectHook {

    private static final String TAG = "LockSettingsStub";
    private static final String SERVICE_NAME = "lock_settings";

    public LockSettingsStub() {
    }

    public static void inject() {
        try {
            if (ServiceManager.checkService == null
                    || ServiceManager.checkService.call(SERVICE_NAME) != null) {
                return;
            }
            Map<String, IBinder> cache = ServiceManager.sCache != null
                    ? ServiceManager.sCache.get() : null;
            if (cache == null) {
                Slog.w(TAG, "ServiceManager.sCache unavailable, cannot install empty "
                        + SERVICE_NAME);
                return;
            }
            cache.put(SERVICE_NAME, new EmptyLockSettings());
        } catch (Throwable t) {
            // must not break HookManager.init()
            Slog.w(TAG, "unable to install empty " + SERVICE_NAME + " service", t);
        }
    }

    @Override
    public void injectHook() {
        inject();
    }

    static final class EmptyLockSettings extends ILockSettings.Stub {
        @Override
        public int[] getRecoverySecretTypes() {
            return new int[0];
        }

        @Override
        public void setRecoverySecretTypes(int[] secretTypes) {
        }
    }
}
