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
package xin.micro.blackbox.client.managers;

import android.os.Bundle;
import android.os.IBinder;

import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

import xin.micro.blackbox.share.StubManifest;
import xin.micro.blackbox.utils.compat.BundleCompat;
import xin.micro.blackbox.utils.provider.ProviderCall;

public class ServicesMain {
    // Guards against re-entrant resolution while the BindProvider call is in flight.
    private static final ThreadLocal<Boolean> resolvingService = ThreadLocal.withInitial(() -> false);
    private static final ServicesMain instance = new ServicesMain();
    private final Map<String, IBinder> services = new ConcurrentHashMap<>();

    private ServicesMain() {

    }

    public static ServicesMain getInstance() {
        return instance;
    }

    public IBinder getService(String name) {
        IBinder binder = services.get(name);
        if (binder != null && binder.isBinderAlive()) {
            return binder;
        }
        if (Boolean.TRUE.equals(resolvingService.get())) {
            return null;
        }
        resolvingService.set(true);
        try {
            Bundle bundle = new Bundle();
            bundle.putString("_VM_|_server_name_", name);
            Bundle vm = ProviderCall.callSafely(StubManifest.getBindProvider(), "VM", null, bundle);
            if (vm == null) {
                return null;
            }
            binder = BundleCompat.getBinder(vm, "_VM_|_server_");
            if (binder != null && binder.isBinderAlive()) {
                services.put(name, binder);
            }
            return binder;
        } finally {
            resolvingService.set(false);
        }
    }

    /** Drop a cached binder; a frozen/restarted server process can still report isBinderAlive(). */
    public void invalidate(String name) {
        services.remove(name);
    }

    public void invalidateAll() {
        services.clear();
    }
}
