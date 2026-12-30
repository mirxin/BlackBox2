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

import android.app.Activity;
import android.app.ActivityManager;
import android.app.WallpaperManager;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.content.res.TypedArray;
import android.os.Build;
import android.util.Log;
import android.view.WindowManager;

import java.util.Locale;

import mirror.com.android.internal.R_Hide;
import xin.micro.blackbox.client.BClient;

public class ActivityFixer {
    private static final String TAG = "ActivityFixer";

    public static void fix(Activity activity) {
        Context baseContext = activity.getBaseContext();
        try {
            TypedArray typedArray = activity.obtainStyledAttributes((R_Hide.styleable.Window.get()));
            if (typedArray != null) {
                boolean showWallpaper = typedArray.getBoolean(R_Hide.styleable.Window_windowShowWallpaper.get(), false);
                if (showWallpaper) {
                    activity.getWindow().setBackgroundDrawable(WallpaperManager.getInstance(activity).getDrawable());
                }
                boolean fullscreen = typedArray.getBoolean(R_Hide.styleable.Window_windowFullscreen.get(), false);
                if (fullscreen) {
                    activity.getWindow().addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);
                }
                typedArray.recycle();
            }
        } catch (Throwable e) {
            Log.w(TAG, "apply window style failed", e);
        }

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.LOLLIPOP) {
            Intent intent = activity.getIntent();
            ApplicationInfo applicationInfo = baseContext.getApplicationInfo();
            PackageManager pm = activity.getPackageManager();
            if (intent != null && activity.isTaskRoot()) {
                String label;
                try {
                    label = String.format(Locale.CHINA, "[B%d]%s",
                            BClient.getUserId(), applicationInfo.loadLabel(pm));
                } catch (Throwable e) {
                    Log.w(TAG, "cannot load activity label", e);
                    return;
                }
                // 绝不把 Bitmap 放进 TaskDescription：Parcel 写入会 SIGSEGV（Java 层捕不到）。
                try {
                    ActivityManager.TaskDescription td =
                            new ActivityManager.TaskDescription(label, null, getTaskColor(activity));
                    activity.setTaskDescription(td);
                } catch (Throwable e) {
                    Log.w(TAG, "setTaskDescription failed, retry label only", e);
                    try {
                        activity.setTaskDescription(new ActivityManager.TaskDescription(label));
                    } catch (Throwable ignored) {
                        Log.w(TAG, "setTaskDescription label-only failed", ignored);
                    }
                }
            }
        }
    }

    // 取主题 colorPrimary，失败用兜底色（避免最近任务卡片全灰）。
    private static int getTaskColor(Activity activity) {
        try {
            android.util.TypedValue tv = new android.util.TypedValue();
            if (activity.getTheme().resolveAttribute(android.R.attr.colorPrimary, tv, true)) {
                return tv.data;
            }
        } catch (Throwable ignored) {
            // Fall back to the default task color.
        }
        return 0xFF3F51B5;
    }
}
