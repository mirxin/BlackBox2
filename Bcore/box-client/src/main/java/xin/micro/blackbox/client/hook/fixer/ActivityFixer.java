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
import android.view.WindowManager;

import java.util.Locale;

import mirror.com.android.internal.R_Hide;
import xin.micro.blackbox.client.BClient;

public class ActivityFixer {

    public static void fix(Activity activity) {
        mirror.android.app.Activity.mActivityInfo.get(activity);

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
            e.printStackTrace();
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
                    e.printStackTrace();
                    return;
                }

                // 关键：绝不把 Bitmap 放进 TaskDescription。
                // Bitmap 一旦进入 Parcel 序列化，会在 native 层 AParcel_writeInt32
                // 触发 SIGSEGV，Java 层 try/catch 无法捕获。
                // 这里只设置 label 和主题色，不传 icon。
                try {
                    ActivityManager.TaskDescription td =
                            new ActivityManager.TaskDescription(label, null, getTaskColor(activity));
                    activity.setTaskDescription(td);
                } catch (Throwable e) {
                    e.printStackTrace();
                    // 再降级：只设置 label
                    try {
                        activity.setTaskDescription(new ActivityManager.TaskDescription(label));
                    } catch (Throwable ignored) {
                        ignored.printStackTrace();
                    }
                }
            }
        }
    }

    /**
     * 取一个安全的主题色，避免 icon 为 null 时最近任务卡片全灰。
     */
    private static int getTaskColor(Activity activity) {
        try {
            // 优先用应用主题的 colorPrimary
            android.util.TypedValue tv = new android.util.TypedValue();
            if (activity.getTheme().resolveAttribute(android.R.attr.colorPrimary, tv, true)) {
                return tv.data;
            }
        } catch (Throwable ignored) {
        }
        return 0xFF3F51B5; // 兜底颜色
    }
}