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
package xin.micro.blackbox.dexkit;

import android.app.Application;
import android.content.pm.ApplicationInfo;
import android.util.Log;

import org.luckypray.dexkit.DexKitBridge;

public final class DexKitCompat {

    public static final String TAG = "BoxDexKit";

    private static final String DEXKIT_LIBRARY = "dexkit";

    private static volatile boolean libraryLoaded;
    private static volatile boolean libraryFailed;

    private DexKitCompat() {
    }

    public static synchronized boolean loadLibrary() {
        if (libraryLoaded) {
            return true;
        }
        if (libraryFailed) {
            return false;
        }
        try {
            System.loadLibrary(DEXKIT_LIBRARY);
            libraryLoaded = true;
            Log.i(TAG, "libdexkit.so loaded");
        } catch (LinkageError | SecurityException error) {
            libraryFailed = true;
            Log.e(TAG, "unable to load libdexkit.so", error);
        }
        return libraryLoaded;
    }

    public static DexKitBridge create(String apkPath) {
        requireLibrary();
        if (apkPath == null || apkPath.isEmpty()) {
            throw new IllegalArgumentException("apkPath is empty");
        }
        return DexKitBridge.create(apkPath);
    }

    public static DexKitBridge create(byte[][] dexBytesArray) {
        requireLibrary();
        if (dexBytesArray == null || dexBytesArray.length == 0) {
            throw new IllegalArgumentException("dexBytesArray is empty");
        }
        for (byte[] dexBytes : dexBytesArray) {
            if (dexBytes == null || dexBytes.length == 0) {
                throw new IllegalArgumentException("dexBytesArray contains an empty dex");
            }
        }
        return DexKitBridge.create(dexBytesArray);
    }

    public static DexKitBridge create(ClassLoader classLoader, boolean useMemoryDexFile) {
        requireLibrary();
        if (classLoader == null) {
            throw new NullPointerException("classLoader == null");
        }
        return DexKitBridge.create(classLoader, useMemoryDexFile);
    }

    public static DexKitBridge createForApplication(Application guestApplication) {
        if (guestApplication == null) {
            throw new IllegalArgumentException("guestApplication == null");
        }
        requireLibrary();

        ClassLoader guestClassLoader = guestApplication.getClassLoader();
        if (guestClassLoader != null) {
            try {
                return DexKitBridge.create(guestClassLoader, false);
            } catch (RuntimeException | LinkageError error) {
                Log.w(TAG, "create bridge from guest ClassLoader failed, fallback to sourceDir",
                        error);
            }
        }

        ApplicationInfo info = guestApplication.getApplicationInfo();
        if (info == null || info.sourceDir == null || info.sourceDir.isEmpty()) {
            throw new IllegalStateException("guest ApplicationInfo.sourceDir is unavailable");
        }
        return DexKitBridge.create(info.sourceDir);
    }

    public static void closeQuietly(DexKitBridge bridge) {
        if (bridge == null) {
            return;
        }
        try {
            bridge.close();
        } catch (RuntimeException | LinkageError error) {
            Log.w(TAG, "close DexKitBridge failed", error);
        }
    }

    private static void requireLibrary() {
        if (!loadLibrary()) {
            throw new IllegalStateException("libdexkit.so is unavailable: check that the DexKit "
                    + "AAR is packaged for this ABI (box-native only builds arm64-v8a)");
        }
    }
}
