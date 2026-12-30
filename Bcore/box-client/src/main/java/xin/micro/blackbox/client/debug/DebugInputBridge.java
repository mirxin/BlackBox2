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
package xin.micro.blackbox.client.debug;

import android.app.Activity;
import android.app.Application;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.graphics.Bitmap;
import android.graphics.Rect;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.SystemClock;
import android.util.DisplayMetrics;
import android.util.Base64;
import android.util.Log;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.PixelCopy;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.widget.TextView;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.util.Map;

import mirror.android.app.ActivityThread;
import xin.micro.blackbox.client.BClient;

/** Injects debug tap/key input into the resumed guest Activity via its own dispatch path. */
public final class DebugInputBridge {
    private static final String TAG = "DebugInput";
    public static final String ACTION = "xin.micro.blackboxa64.DEBUG_INPUT";

    private static volatile Activity resumedActivity;
    private static boolean installed;

    private DebugInputBridge() {
    }

    public static void install(Application application) {
        if (application == null || installed) {
            return;
        }
        installed = true;

        application.registerActivityLifecycleCallbacks(new Application.ActivityLifecycleCallbacks() {
            @Override
            public void onActivityCreated(Activity activity, Bundle savedInstanceState) {
                // Set before decor attaches to WindowManager to avoid a Surface relayout.
                applyLockOverlay(activity);
            }

            @Override
            public void onActivityStarted(Activity activity) {
            }

            @Override
            public void onActivityResumed(Activity activity) {
                resumedActivity = activity;
            }

            @Override
            public void onActivityPaused(Activity activity) {
                if (resumedActivity == activity) {
                    resumedActivity = null;
                }
            }

            @Override
            public void onActivityStopped(Activity activity) {
            }

            @Override
            public void onActivitySaveInstanceState(Activity activity, Bundle outState) {
            }

            @Override
            public void onActivityDestroyed(Activity activity) {
                if (resumedActivity == activity) {
                    resumedActivity = null;
                }
            }
        });
        BroadcastReceiver receiver = new BroadcastReceiver() {
            @Override
            public void onReceive(Context context, Intent intent) {
                if (intent == null || !ACTION.equals(intent.getAction())) {
                    return;
                }
                Activity activity = resumedActivity != null ? resumedActivity : currentActivity();
                if (activity == null) {
                    Log.w(TAG, "debug input: no resumed activity");
                    return;
                }
                try {
                    if (intent.getBooleanExtra("shot", false)) {
                        captureScreen(activity);
                        return;
                    }
                    if (intent.getBooleanExtra("dump", false)) {
                        dumpView(activity.getWindow().getDecorView(), 0, new int[]{0});
                        return;
                    }
                    int key = intent.getIntExtra("key", -1);
                    if (key >= 0) {
                        dispatchKey(activity, key);
                        Log.i(TAG, "debug input: key=" + key + " -> " + activity.getClass().getName());
                        return;
                    }
                    float x = intent.getFloatExtra("x", -1f);
                    float y = intent.getFloatExtra("y", -1f);
                    dispatchTap(activity, x, y);
                    Log.i(TAG, "debug input: tap " + x + "," + y + " -> "
                            + activity.getClass().getName());
                } catch (Throwable error) {
                    Log.w(TAG, "debug input dispatch failed", error);
                }
            }
        };
        IntentFilter filter = new IntentFilter(ACTION);
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                application.registerReceiver(receiver, filter, Context.RECEIVER_EXPORTED);
            } else {
                application.registerReceiver(receiver, filter);
            }
        } catch (Throwable error) {
            Log.w(TAG, "debug input receiver registration failed", error);
        }
    }

    // Debug only: show the guest Activity above the keyguard when the host sets lock_overlay.
    private static void applyLockOverlay(Activity activity) {
        try {
            File flag = new File(
                    "/data/user/0/xin.micro.blackboxa64/files/force_show_when_locked");
            if (!flag.exists()) {
                return;
            }
            // Keep the screen on: lock timeout destroys the Surface while GL threads still render.
            activity.getWindow().addFlags(
                    android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O_MR1) {
                activity.setShowWhenLocked(true);
                activity.setTurnScreenOn(true);
            } else {
                activity.getWindow().addFlags(
                        android.view.WindowManager.LayoutParams.FLAG_SHOW_WHEN_LOCKED
                                | android.view.WindowManager.LayoutParams.FLAG_TURN_SCREEN_ON);
            }
        } catch (Throwable error) {
            Log.w(TAG, "showWhenLocked failed", error);
        }
    }

    private static Activity currentActivity() {
        try {
            Map<IBinder, Object> records = ActivityThread.mActivities.get(BClient.mainThread());
            if (records == null) {
                return null;
            }
            Activity result = null;
            synchronized (records) {
                for (Object record : records.values()) {
                    Activity activity = ActivityThread.ActivityClientRecord.activity.get(record);
                    if (activity != null && !activity.isFinishing()) {
                        result = activity;
                    }
                }
            }
            return result;
        } catch (Throwable error) {
            return null;
        }
    }

    private static void dispatchTap(Activity activity, float x, float y) {
        DisplayMetrics metrics = activity.getResources().getDisplayMetrics();
        if (x < 0) {
            x = metrics.widthPixels / 2f;
        }
        if (y < 0) {
            y = metrics.heightPixels * 0.5f;
        }
        long now = SystemClock.uptimeMillis();
        MotionEvent down = MotionEvent.obtain(now, now, MotionEvent.ACTION_DOWN, x, y, 0);
        MotionEvent up = MotionEvent.obtain(now, now + 60, MotionEvent.ACTION_UP, x, y, 0);
        try {
            activity.dispatchTouchEvent(down);
            activity.dispatchTouchEvent(up);
        } finally {
            down.recycle();
            up.recycle();
        }
    }

    private static void dispatchKey(Activity activity, int keyCode) {
        long now = SystemClock.uptimeMillis();
        KeyEvent down = new KeyEvent(now, now, KeyEvent.ACTION_DOWN, keyCode, 0);
        KeyEvent up = new KeyEvent(now, now + 60, KeyEvent.ACTION_UP, keyCode, 0);
        activity.dispatchKeyEvent(down);
        activity.dispatchKeyEvent(up);
    }

    private static void captureScreen(final Activity activity) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O) {
            Log.w(TAG, "screenshot requires API 26");
            return;
        }
        final Window window = activity.getWindow();
        final View decor = window.getDecorView();
        final int width = decor.getWidth();
        final int height = decor.getHeight();
        if (width <= 0 || height <= 0) {
            Log.w(TAG, "screenshot: empty window " + width + "x" + height);
            return;
        }
        final Bitmap bitmap = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
        try {
            PixelCopy.request(window, bitmap, new PixelCopy.OnPixelCopyFinishedListener() {
                @Override
                public void onPixelCopyFinished(int copyResult) {
                    if (copyResult != PixelCopy.SUCCESS) {
                        Log.w(TAG, "screenshot failed: " + copyResult);
                        bitmap.recycle();
                        return;
                    }
                    publishScreenshot(bitmap);
                }
            }, new Handler(Looper.getMainLooper()));
        } catch (Throwable error) {
            bitmap.recycle();
            Log.w(TAG, "screenshot request failed", error);
        }
    }

    private static void publishScreenshot(Bitmap source) {
        try {
            int width = source.getWidth();
            int height = source.getHeight();
            int targetWidth = 360;
            int targetHeight = Math.max(1, height * targetWidth / Math.max(1, width));
            Bitmap scaled = Bitmap.createScaledBitmap(source, targetWidth, targetHeight, true);
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            scaled.compress(Bitmap.CompressFormat.JPEG, 55, out);
            if (scaled != source) {
                scaled.recycle();
            }
            byte[] bytes = out.toByteArray();
            String encoded = Base64.encodeToString(bytes, Base64.NO_WRAP);
            Log.i(TAG, "SHOT size=" + width + "x" + height + " scaled="
                    + targetWidth + "x" + targetHeight + " bytes=" + bytes.length);
            final int chunk = 800;
            for (int offset = 0; offset < encoded.length(); offset += chunk) {
                Log.i(TAG, "SHOT:" + encoded.substring(offset,
                        Math.min(encoded.length(), offset + chunk)));
            }
            Log.i(TAG, "SHOT_END");
        } catch (Throwable error) {
            Log.w(TAG, "screenshot publish failed", error);
        } finally {
            source.recycle();
        }
    }

    private static void dumpView(View view, int depth, int[] count) {
        if (view == null || count[0] > 400) {
            return;
        }
        count[0]++;
        try {
            Rect bounds = new Rect();
            view.getGlobalVisibleRect(bounds);
            StringBuilder builder = new StringBuilder();
            for (int i = 0; i < depth; i++) {
                builder.append(' ');
            }
            builder.append(view.getClass().getSimpleName())
                    .append(" [").append(bounds.left).append(',').append(bounds.top)
                    .append(',').append(bounds.right).append(',').append(bounds.bottom)
                    .append("]");
            if (view instanceof TextView) {
                CharSequence text = ((TextView) view).getText();
                if (text != null && text.length() > 0) {
                    builder.append(" text=").append(text.toString().replace('\n', ' '));
                }
            }
            Log.i(TAG, "UI " + builder);
        } catch (Throwable ignored) {
            // Debug view dump is best-effort.
        }
        if (view instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) view;
            for (int i = 0; i < group.getChildCount(); i++) {
                dumpView(group.getChildAt(i), depth + 1, count);
            }
        }
    }
}
