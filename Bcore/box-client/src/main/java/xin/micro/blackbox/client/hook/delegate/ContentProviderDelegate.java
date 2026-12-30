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
package xin.micro.blackbox.client.hook.delegate;

import android.net.Uri;
import android.os.IInterface;
import android.util.ArrayMap;

import java.util.HashSet;
import java.util.Set;

import mirror.android.app.ActivityThread;
import mirror.android.app.IActivityManager;
import mirror.android.content.ContentProviderHolderOreo;
import mirror.android.providers.Settings;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.proxies.context.providers.ContentProviderStub;
import xin.micro.blackbox.client.hook.proxies.context.providers.SettingsProviderStub;
import xin.micro.blackbox.utils.compat.BuildCompat;

/** 隔离访客与真实 Provider：把 holder 与 ActivityThread 缓存里的 Provider 换成包装实现。 */
public class ContentProviderDelegate {
    public static final String TAG = "ContentProviderDelegate";
    private static final Set<String> injected = new HashSet<>();

    public static void update(Object holder, String auth) {
        IInterface iInterface;
        if (BuildCompat.isOreo()) {
            iInterface = ContentProviderHolderOreo.provider.get(holder);
        } else {
            iInterface = IActivityManager.ContentProviderHolder.provider.get(holder);
        }

        // 已包装则跳过，避免嵌套代理。
        if (ContentProviderStub.isWrapped(iInterface))
            return;

        IInterface vContentProvider;
        switch (auth) {
            case "settings":
                vContentProvider = SettingsProviderStub.wrap(iInterface, ClientCore.getInstance().getHostPackageName());
                break;
            default:
                vContentProvider = ContentProviderStub.wrap(iInterface, ClientCore.getInstance().getHostPackageName());
                break;
        }
        if (BuildCompat.isOreo()) {
            ContentProviderHolderOreo.provider.set(holder, vContentProvider);
        } else {
            IActivityManager.ContentProviderHolder.provider.set(holder, vContentProvider);
        }
    }

    public static void init() {
        clearSettingProvider();
        // 触发 settings provider 建立后，替换 ActivityThread 缓存里的 Provider。
        ClientCore.getInstance().getContext().getContentResolver().call(Uri.parse("content://settings"), "", null, null);
        Object activityThread = BClient.mainThread();
        ArrayMap<Object, Object> map = (ArrayMap<Object, Object>) ActivityThread.mProviderMap.get(activityThread);

        for (Object value : map.values()) {
            String[] names = ActivityThread.ProviderClientRecordP.mNames.get(value);
            if (names == null || names.length <= 0) {
                continue;
            }
            String providerName = names[0];
            if (!injected.contains(providerName)) {
                injected.add(providerName);
                final IInterface iInterface = ActivityThread.ProviderClientRecordP.mProvider.get(value);
                if (ContentProviderStub.isWrapped(iInterface))
                    continue;
                ActivityThread.ProviderClientRecordP.mProvider.set(value, ContentProviderStub.wrap(iInterface, ClientCore.getInstance().getHostPackageName()));
                ActivityThread.ProviderClientRecordP.mNames.set(value, new String[]{providerName});
            }
        }
    }

    public static void clearSettingProvider() {
        Object cache;
        cache = Settings.System.sNameValueCache.get();
        if (cache != null) {
            clearContentProvider(cache);
        }
        cache = Settings.Secure.sNameValueCache.get();
        if (cache != null) {
            clearContentProvider(cache);
        }
        if (Settings.Global.TYPE != null) {
            cache = Settings.Global.sNameValueCache.get();
            if (cache != null) {
                clearContentProvider(cache);
            }
        }
    }

    private static void clearContentProvider(Object cache) {
        if (BuildCompat.isOreo()) {
            Object holder = Settings.NameValueCacheOreo.mProviderHolder.get(cache);
            if (holder != null) {
                Settings.ContentProviderHolder.mContentProvider.set(holder, null);
            }
        } else {
            Settings.NameValueCache.mContentProvider.set(cache, null);
        }
    }
}
