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
import android.content.pm.ProviderInfo;
import android.os.Binder;
import android.text.TextUtils;

import java.util.ArrayList;
import java.util.List;

import mirror.android.app.ActivityThread;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.delegate.ContentProviderDelegate;
import xin.micro.blackbox.client.hook.provider.ProviderClassFilter;
import xin.micro.blackbox.utils.Slog;

final class ProviderInstaller {

    private static final String TAG = BClient.TAG;

    private final List<ProviderInfo> deferredProviders = new ArrayList<>();

    void installAll(Context context, String processName, List<ProviderInfo> providers) {
        long origId = Binder.clearCallingIdentity();
        try {
            for (ProviderInfo providerInfo : providers) {
                try {
                    if (processName.equals(providerInfo.processName)
                            && !install(context, providerInfo)) {
                        deferredProviders.add(providerInfo);
                    }
                } catch (Throwable ignored) {
                    // One provider failure must not stop the others.
                }
            }
        } finally {
            Binder.restoreCallingIdentity(origId);
            ContentProviderDelegate.init();
        }
    }

    void retryDeferred(Context context) {
        if (deferredProviders.isEmpty() || context == null) {
            return;
        }
        long origId = Binder.clearCallingIdentity();
        try {
            java.util.Iterator<ProviderInfo> iterator = deferredProviders.iterator();
            while (iterator.hasNext()) {
                ProviderInfo providerInfo = iterator.next();
                if (install(context, providerInfo)) {
                    iterator.remove();
                }
            }
        } finally {
            Binder.restoreCallingIdentity(origId);
        }
        for (ProviderInfo providerInfo : deferredProviders) {
            Slog.w(TAG, "provider still unavailable after Application.onCreate, skipped: "
                    + providerInfo.name + " (authority=" + providerInfo.authority + ")");
        }
        deferredProviders.clear();
        ContentProviderDelegate.init();
    }

    private boolean install(Context context, ProviderInfo providerInfo) {
        if (providerInfo == null) {
            return true;
        }
        String className = providerInfo.name;
        if (TextUtils.isEmpty(className)) {
            return true;
        }
        if (className.startsWith(".") && !TextUtils.isEmpty(providerInfo.packageName)) {
            className = providerInfo.packageName + className;
        }
        if (ProviderClassFilter.isAntiDetectProvider(className)) {
            Slog.w(TAG, "skip anti-detect provider: " + className
                    + " (authority=" + providerInfo.authority + ")");
            return true;
        }
        if (ProviderClassFilter.isProblematicClass(className)) {
            Slog.w(TAG, "skip problematic provider class: " + className);
            return true;
        }
        ClassLoader classLoader = context == null ? null : context.getClassLoader();
        if (classLoader == null || !isClassAvailable(classLoader, className)) {
            Slog.w(TAG, "provider class not available yet, defer: " + className
                    + " (authority=" + providerInfo.authority + ")");
            return false;
        }
        try {
            ActivityThread.installProvider(BClient.mainThread(), context, providerInfo, null);
            return true;
        } catch (Throwable e) {
            Slog.w(TAG, "install provider failed, defer: " + className
                    + " (authority=" + providerInfo.authority + ")", e);
            return false;
        }
    }

    private static boolean isClassAvailable(ClassLoader classLoader, String className) {
        try {
            classLoader.loadClass(className);
            return true;
        } catch (Throwable ignored) {
            return false;
        }
    }
}
