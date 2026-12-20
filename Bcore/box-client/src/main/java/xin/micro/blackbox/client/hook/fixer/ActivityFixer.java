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
