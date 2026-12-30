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

import android.app.Application;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;

import java.util.List;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.managers.BActivityManager;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.entity.am.ReceiverData;
import xin.micro.blackbox.utils.Slog;

public final class GuestReceivers {

    private static final String TAG = BClient.TAG;

    private GuestReceivers() {
    }

    public static void register(Application application, ClassLoader classLoader) {
        try {
            Intent intent = new Intent();
            intent.setPackage(application.getPackageName());
            List<ResolveInfo> resolves = BPackageManager.get().queryBroadcastReceivers(intent,
                    PackageManager.GET_RESOLVED_FILTER, null, BClient.getUserId());
            if (resolves == null) {
                return;
            }
            for (ResolveInfo resolve : resolves) {
                try {
                    ActivityInfo info = resolve.activityInfo;
                    if (info == null) {
                        continue;
                    }
                    if (info.processName != null
                            && !info.processName.equals(BClient.getVProcessName())) {
                        continue;
                    }
                    ClassLoader loader = classLoader != null
                            ? classLoader : application.getClassLoader();
                    BroadcastReceiver receiver = (BroadcastReceiver) loader
                            .loadClass(info.name).newInstance();
                    application.registerReceiver(receiver, resolve.filter);
                } catch (Throwable e) {
                    Slog.d(TAG, "Unable to registerReceiver "
                            + (resolve.activityInfo == null ? "?" : resolve.activityInfo.name)
                            + ": " + e);
                }
            }
        } catch (Throwable t) {
            Slog.w(TAG, "registerReceivers failed", t);
        }
    }

    public static void deliver(ReceiverData data, Application application) {
        BroadcastReceiver receiver = null;
        Intent intent = data.intent;
        ActivityInfo activityInfo = data.activityInfo;
        BroadcastReceiver.PendingResult pendingResult = data.data.build();
        try {
            Context baseContext = application.getBaseContext();
            ClassLoader classLoader = baseContext.getClassLoader();
            intent.setExtrasClassLoader(classLoader);
            receiver = (BroadcastReceiver) classLoader.loadClass(activityInfo.name).newInstance();
            mirror.android.content.BroadcastReceiver.setPendingResult.call(receiver, pendingResult);
            receiver.onReceive(baseContext, intent);
            BroadcastReceiver.PendingResult finish =
                    mirror.android.content.BroadcastReceiver.getPendingResult.call(receiver);
            if (finish != null) {
                finish.finish();
            }
            BActivityManager.get().finishBroadcast(data.data);
        } catch (Throwable throwable) {
            Slog.e(TAG, "Error receiving broadcast " + intent + " in " + receiver, throwable);
        }
    }
}
