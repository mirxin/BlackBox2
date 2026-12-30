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
package xin.micro.blackbox.client.hook.proxies.wallpaper;

import android.content.Context;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.AidlParcelCodec;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.managers.BPackageManager;

/**
 * IWallpaperManager: replaces guest package strings with the host package. getWallpaper /
 * getWallpaperWithFeature / setWallpaper have an out Bundle, so their direction tables are required.
 */
public final class WallpaperManagerStub {

    private static final String TAG = "WallpaperManagerStub";
    private static final String DESCRIPTOR = "android.app.IWallpaperManager";
    private static final String SERVICE = Context.WALLPAPER_SERVICE;

    private WallpaperManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; wallpaper hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("setWallpaper", new CallingPackageHook("setWallpaper"));
            hooks.put("getWallpaper", new CallingPackageHook("getWallpaper"));
            hooks.put("getWallpaperWithFeature", new CallingPackageHook("getWallpaperWithFeature"));
            hooks.put("clearWallpaper", new CallingPackageHook("clearWallpaper"));
            hooks.put("isWallpaperSupported", new CallingPackageHook("isWallpaperSupported"));
            hooks.put("isSetWallpaperAllowed", new CallingPackageHook("isSetWallpaperAllowed"));
            hooks.put("setWallpaperComponentChecked",
                    new CallingPackageHook("setWallpaperComponentChecked"));
            hooks.put("setDimensionHints", new CallingPackageHook("setDimensionHints"));
            hooks.put("setDisplayPadding", new CallingPackageHook("setDisplayPadding"));

            final Map<String, int[]> outParams = new HashMap<>();
            outParams.put("setWallpaper", new int[]{
                    AidlParcelCodec.DIR_IN,    // String name
                    AidlParcelCodec.DIR_IN,    // String callingPackage
                    AidlParcelCodec.DIR_IN,    // Rect cropHint
                    AidlParcelCodec.DIR_IN,    // boolean allowBackup
                    AidlParcelCodec.DIR_OUT,   // out Bundle extras
                    AidlParcelCodec.DIR_IN,    // int which
                    AidlParcelCodec.DIR_IN,    // IWallpaperManagerCallback completion
                    AidlParcelCodec.DIR_IN,    // int userId
            });
            outParams.put("getWallpaper", new int[]{
                    AidlParcelCodec.DIR_IN,    // String callingPkg
                    AidlParcelCodec.DIR_IN,    // IWallpaperManagerCallback cb
                    AidlParcelCodec.DIR_IN,    // int which
                    AidlParcelCodec.DIR_OUT,   // out Bundle outParams
                    AidlParcelCodec.DIR_IN,    // int userId
            });
            outParams.put("getWallpaperWithFeature", new int[]{
                    AidlParcelCodec.DIR_IN,    // String callingPkg
                    AidlParcelCodec.DIR_IN,    // String callingFeatureId
                    AidlParcelCodec.DIR_IN,    // IWallpaperManagerCallback cb
                    AidlParcelCodec.DIR_IN,    // int which
                    AidlParcelCodec.DIR_OUT,   // out Bundle outParams
                    AidlParcelCodec.DIR_IN,    // int userId
            });

            NativeBinderRegistry.register(new NativeBinderRegistry.Interface(
                    DESCRIPTOR, interfaceClass, hooks, outParams));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register wallpaper hooks", t);
        }
    }

    /** Replaces every String equal to an installed guest package with the host package. */
    static final class CallingPackageHook extends BinderMethodHook {

        private final String methodName;

        CallingPackageHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null) {
                final String host = ClientCore.getInstance().getHostPackageName();
                for (int i = 0; i < args.length; i++) {
                    if (!(args[i] instanceof String value)) {
                        continue;
                    }
                    if (value.equals(host)) {
                        continue;
                    }
                    if (BPackageManager.get().isInstalled(value, BClient.getUserId())) {
                        args[i] = host;
                    }
                }
            }
            return NativeCalls.callQuietly(SERVICE, methodName, args);
        }

        @Override
        protected boolean returnsNullResult() {
            // void methods and null-returning queries must both claim
            return true;
        }
    }
}
