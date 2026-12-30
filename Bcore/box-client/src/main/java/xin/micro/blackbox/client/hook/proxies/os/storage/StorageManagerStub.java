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
package xin.micro.blackbox.client.hook.proxies.os.storage;

import android.os.Process;
import android.util.Log;

import java.io.File;
import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.HookUtils;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.managers.BStorageManager;
import xin.micro.blackbox.utils.compat.BuildCompat;

/** mount service: local volume list and local mkdirs, never the real StorageManagerService. */
public final class StorageManagerStub {

    private static final String TAG = "StorageManagerStub";
    private static final String DESCRIPTOR_STORAGE = "android.os.storage.IStorageManager";
    private static final String DESCRIPTOR_MOUNT = "android.os.storage.IMountService";

    private StorageManagerStub() {
    }

    public static void register() {
        final String descriptor = BuildCompat.isOreo() ? DESCRIPTOR_STORAGE : DESCRIPTOR_MOUNT;
        final Class<?> interfaceClass = NativeCalls.interfaceOf(descriptor);
        if (interfaceClass == null) {
            Log.w(TAG, descriptor + " unavailable; mount hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            put(hooks, interfaceClass, "getVolumeList", new GetVolumeListHook());
            put(hooks, interfaceClass, "mkdirs", new MkdirsHook());

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(descriptor, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register mount hooks", t);
        }
    }

    private static void put(Map<String, BinderMethodHook> hooks, Class<?> interfaceClass,
                            String name, BinderMethodHook hook) {
        if (HookUtils.findMethod(interfaceClass, name) == null) {
            Log.i(TAG, "interface has no " + name + " on this ROM, skip");
            return;
        }
        hooks.put(name, hook);
    }

    /** getVolumeList(uid, packageName, flags): always answered locally. */
    static final class GetVolumeListHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length < 3) {
                return BStorageManager.get().getVolumeList(
                        Process.myUid(), null, 0, BClient.getUserId());
            }
            final int uid = args[0] instanceof Integer ? (Integer) args[0] : Process.myUid();
            final String packageName = args[1] instanceof String ? (String) args[1] : null;
            final int flags = args[2] instanceof Integer ? (Integer) args[2] : 0;
            return BStorageManager.get().getVolumeList(uid, packageName, flags,
                    BClient.getUserId());
        }
    }

    /** mkdirs(..., path): create the directory locally; never forward to the real service. */
    static final class MkdirsHook extends BinderMethodHook {
        private final ThreadLocal<Boolean> handled = new ThreadLocal<>();

        @Override
        protected Object beforeHook(Object[] args) {
            final String path = HookUtils.lastString(args);
            if (path == null) {
                return null;
            }
            final File dir = new File(path);
            if (dir.exists()) {
                return null;
            }
            try {
                dir.mkdirs();
            } catch (Throwable t) {
                Log.w(TAG, "mkdirs failed: " + path, t);
            }
            handled.set(Boolean.TRUE);
            return null;
        }

        @Override
        protected boolean returnsNullResult() {
            final Boolean hit = handled.get();
            handled.remove();
            return Boolean.TRUE.equals(hit);
        }
    }
}
