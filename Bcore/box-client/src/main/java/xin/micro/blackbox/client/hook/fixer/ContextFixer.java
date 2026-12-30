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
package xin.micro.blackbox.client.hook.fixer;

import android.content.Context;
import android.content.ContextWrapper;
import android.util.Log;

import java.lang.reflect.Field;
import java.lang.reflect.Method;

import mirror.android.app.ContextImpl;
import mirror.android.app.ContextImplKitkat;
import mirror.android.content.ContentResolverJBMR2;
import xin.micro.blackbox.client.ClientCore;

/** 把虚拟应用 Context 的包名/Op 包名/AttributionSource 改成宿主包名，避免系统服务权限拒绝。 */
public class ContextFixer {
    public static final String TAG = "ContextFixer";

    public static void fix(Context context) {
        try {
            int deep = 0;
            while (context instanceof ContextWrapper) {
                context = ((ContextWrapper) context).getBaseContext();
                deep++;
                if (deep >= 10) {
                    return;
                }
            }
            String hostPackageName = ClientCore.getInstance().getHostPackageName();

            ContextImpl.mPackageManager.set(context, null);
            try {
                context.getPackageManager();
            } catch (Throwable e) {
                Log.w(TAG, "recreate PackageManager failed", e);
            }

            ContextImpl.mBasePackageName.set(context, hostPackageName);
            ContextImplKitkat.mOpPackageName.set(context, hostPackageName);
            // Android 12+ getOpPackageName 读 mAttributionSource，必须同步改包名。
            fixAttributionSource(context, hostPackageName);

            ContentResolverJBMR2.mPackageName.set(context.getContentResolver(), hostPackageName);
        } catch (Exception e) {
            Log.w(TAG, "fix context failed", e);
        }
    }

    private static void fixAttributionSource(Context context, String hostPackageName) {
        if (ContextImpl.mAttributionSource == null) {
            // Android 11- 没有该字段。
            return;
        }
        Object attributionSource = ContextImpl.mAttributionSource.get(context);
        if (attributionSource == null) {
            return;
        }

        try {
            Method withPackageName = attributionSource.getClass()
                    .getMethod("withPackageName", String.class);
            Object fixedSource = withPackageName.invoke(attributionSource, hostPackageName);
            if (fixedSource != null) {
                ContextImpl.mAttributionSource.set(context, fixedSource);
                return;
            }
        } catch (Throwable ignored) {
            // withPackageName 不可用时退回直接改 state。
        }

        try {
            Field stateField = attributionSource.getClass()
                    .getDeclaredField("mAttributionSourceState");
            stateField.setAccessible(true);
            Object state = stateField.get(attributionSource);
            if (state == null) {
                return;
            }
            Field packageNameField = state.getClass().getDeclaredField("packageName");
            packageNameField.setAccessible(true);
            packageNameField.set(state, hostPackageName);
        } catch (Throwable e) {
            Log.w(TAG, "unable to rewrite AttributionSource package name", e);
        }
    }
}
