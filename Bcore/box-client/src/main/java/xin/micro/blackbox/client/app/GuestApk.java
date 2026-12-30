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
package xin.micro.blackbox.client.app;

import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.content.res.AssetManager;
import android.content.res.Resources;
import android.util.Log;

import java.io.File;
import java.lang.reflect.Field;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.zip.ZipFile;

import mirror.android.app.LoadedApk;
import xin.micro.blackbox.client.BClient;

final class GuestApk {

    private static final String TAG = BClient.TAG;

    private GuestApk() {
    }

    static void applySplitApks(Object loadedApk, ApplicationInfo applicationInfo) {
        String[] splitDirs = splitDirs(applicationInfo);
        if (loadedApk == null || splitDirs == null) {
            return;
        }
        if (LoadedApk.mSplitResDirs != null) {
            LoadedApk.mSplitResDirs.set(loadedApk, splitDirs);
        }
        if (LoadedApk.mSplitAppDirs != null) {
            LoadedApk.mSplitAppDirs.set(loadedApk, splitDirs);
        }
        Log.i(TAG, "guest split apks: " + Arrays.toString(splitDirs));
    }

    static String[] splitDirs(ApplicationInfo applicationInfo) {
        if (applicationInfo == null) {
            return null;
        }
        String[] splitDirs = filterReadableSplits(applicationInfo.splitSourceDirs);
        if (splitDirs == null) {
            splitDirs = filterReadableSplits(applicationInfo.splitPublicSourceDirs);
        }
        return splitDirs;
    }

    private static String[] filterReadableSplits(String[] splitDirs) {
        if (splitDirs == null || splitDirs.length == 0) {
            return null;
        }
        List<String> readable = new ArrayList<>(splitDirs.length);
        for (String splitDir : splitDirs) {
            if (splitDir == null) {
                continue;
            }
            File file = new File(splitDir);
            if (!file.isFile() || !file.canRead()) {
                Log.w(TAG, "guest split apk is not readable: " + splitDir);
                continue;
            }
            readable.add(splitDir);
        }
        return readable.isEmpty() ? null : readable.toArray(new String[0]);
    }

    static void installResources(ApplicationInfo applicationInfo, Context packageContext) {
        try {
            Resources guestResources = packageContext.getResources();
            AssetManager assets = guestResources.getAssets();
            int baseCookie = mirror.android.content.res.AssetManager.addAssetPath.call(assets,
                    applicationInfo.sourceDir);
            if (baseCookie == 0) {
                Log.e(TAG, "unable to add guest APK resource path: " + applicationInfo.sourceDir);
                return;
            }
            String[] splitDirs = splitDirs(applicationInfo);
            if (splitDirs != null) {
                for (String splitSourceDir : splitDirs) {
                    Integer splitCookie = mirror.android.content.res.AssetManager.addAssetPath
                            .call(assets, splitSourceDir);
                    if (splitCookie == null || splitCookie == 0) {
                        Log.w(TAG, "unable to add guest split APK resource path: " + splitSourceDir);
                    }
                }
            }
            logMissingGuestResource(guestResources, networkSecurityConfigRes(applicationInfo),
                    "network security config", applicationInfo.sourceDir);
            logMissingGuestResource(guestResources, applicationInfo.labelRes,
                    "application label", applicationInfo.sourceDir);
        } catch (Throwable e) {
            Log.e(TAG, "unable to install guest APK resources", e);
        }
    }

    static void sanitizeNetworkSecurityConfigResource(ApplicationInfo applicationInfo,
                                                      Context packageContext) {
        try {
            Field configField = ApplicationInfo.class.getDeclaredField("networkSecurityConfigRes");
            configField.setAccessible(true);
            int resourceId = configField.getInt(applicationInfo);
            if (resourceId == 0) {
                return;
            }
            try {
                packageContext.getResources().getResourceEntryName(resourceId);
            } catch (Resources.NotFoundException e) {
                configField.setInt(applicationInfo, 0);
                Log.w(TAG, "guest network security config resource is unavailable; using platform defaults", e);
            }
        } catch (Throwable e) {
            Log.w(TAG, "unable to validate guest network security config resource", e);
        }
    }

    static void logState(ApplicationInfo applicationInfo) {
        try {
            List<String> paths = new ArrayList<>();
            if (applicationInfo.sourceDir != null) {
                paths.add(applicationInfo.sourceDir);
            }
            String[] splitDirs = splitDirs(applicationInfo);
            if (splitDirs != null) {
                Collections.addAll(paths, splitDirs);
            }
            for (String path : paths) {
                File file = new File(path);
                try (ZipFile zip = new ZipFile(file)) {
                    Log.i(TAG, "guest apk " + path + " size=" + file.length()
                            + " entries=" + zip.size());
                } catch (Throwable e) {
                    Log.e(TAG, "guest apk is not a readable zip: " + path
                            + " size=" + file.length(), e);
                }
            }
        } catch (Throwable ignored) {
            // Diagnostic logging must never break startup.
        }
    }

    private static int networkSecurityConfigRes(ApplicationInfo applicationInfo) {
        try {
            Field configField = ApplicationInfo.class.getDeclaredField("networkSecurityConfigRes");
            configField.setAccessible(true);
            return configField.getInt(applicationInfo);
        } catch (Throwable e) {
            Log.w(TAG, "unable to read guest network security config resource", e);
            return 0;
        }
    }

    private static void logMissingGuestResource(Resources resources, int resourceId,
                                                String resourceName, String sourceDir) {
        if (resourceId == 0) {
            return;
        }
        try {
            resources.getResourceEntryName(resourceId);
        } catch (Resources.NotFoundException e) {
            Log.e(TAG, "guest APK resource table is missing " + resourceName + " 0x"
                    + Integer.toHexString(resourceId) + " (" + sourceDir + ")", e);
        }
    }
}
