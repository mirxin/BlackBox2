package com.example.cfxf;

import android.app.Activity;
import android.app.Application;
import android.content.Context;
import android.graphics.Color;
import android.graphics.PixelFormat;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import android.provider.Settings;
import android.util.Log;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;
import android.view.ViewGroup;
import android.view.ViewParent;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.lang.ref.WeakReference;

/**
 * 碰撞体悬浮窗：收起时是一个小胶囊，展开后显示一次快照的全部统计与刚体列表。
 *
 * <p>优先挂成系统悬浮窗（{@code TYPE_APPLICATION_OVERLAY}），没有悬浮窗权限时退回当前
 * Activity 的 content 容器，保证未授权也能用。</p>
 *
 * <p>读取在独立线程上跑，UI 线程只负责把返回的文本贴上去；读取本身有 8 秒上限，
 * 期间再点刷新会被忽略，不会排队堆叠。</p>
 */
final class CfxfOverlay {

    private static final String TAG = "CfxfOverlay";
    private static final long REFRESH_INTERVAL_MS = 2000L;
    private static final int MAX_BODIES = 12;

    private final Application application;
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private final HandlerThread workerThread = new HandlerThread("cfxf-capture");
    private final Handler worker;
    private final WindowManager windowManager;
    /** 悬浮窗左上角位置：系统窗口走 LayoutParams，容器模式走 translation。 */
    private int offsetX;
    private int offsetY;

    private final FrameLayout root;
    private final LinearLayout compactView;
    private final TextView compactLabel;
    private final LinearLayout panel;
    private final TextView output;
    private final TextView status;

    private WeakReference<Activity> activityRef = new WeakReference<>(null);
    private boolean attachedSystem;
    private boolean attachedDecor;
    private boolean expanded;
    private boolean refreshing;
    private String lastText = "";

    private final Runnable refreshTask = new Runnable() {
        @Override
        public void run() {
            if (!expanded) {
                return;
            }
            refresh();
            mainHandler.postDelayed(this, REFRESH_INTERVAL_MS);
        }
    };

    private final Application.ActivityLifecycleCallbacks lifecycleCallbacks =
            new Application.ActivityLifecycleCallbacks() {
                @Override
                public void onActivityCreated(Activity activity, Bundle savedInstanceState) {
                }

                @Override
                public void onActivityStarted(Activity activity) {
                }

                @Override
                public void onActivityResumed(Activity activity) {
                    activityRef = new WeakReference<>(activity);
                    if (!attachedSystem) {
                        attachDecor();
                    }
                }

                @Override
                public void onActivityPaused(Activity activity) {
                }

                @Override
                public void onActivityStopped(Activity activity) {
                }

                @Override
                public void onActivitySaveInstanceState(Activity activity, Bundle outState) {
                }

                @Override
                public void onActivityDestroyed(Activity activity) {
                    if (activityRef.get() == activity) {
                        activityRef.clear();
                        if (attachedDecor) {
                            detachDecor();
                        }
                    }
                }
            };

    private CfxfOverlay(Application application) {
        this.application = application;
        final float density = application.getResources().getDisplayMetrics().density;
        this.offsetY = Math.round(120 * density);
        this.windowManager = (WindowManager) application.getSystemService(Context.WINDOW_SERVICE);
        this.workerThread.start();
        this.worker = new Handler(workerThread.getLooper());

        final int pad = dp(10);

        root = new FrameLayout(application);
        root.setLayoutParams(new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        compactLabel = new TextView(application);
        compactLabel.setTextColor(Color.WHITE);
        compactLabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        compactLabel.setPadding(pad, dp(6), pad, dp(6));
        compactLabel.setText("碰撞 · 点开");

        compactView = new LinearLayout(application);
        compactView.setBackground(rounded(dp(18), 0xE6202124));
        compactView.addView(compactLabel);
        compactView.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                setExpanded(true);
            }
        });
        installDrag(compactView);
        root.addView(compactView, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        panel = new LinearLayout(application);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setBackground(rounded(dp(10), 0xF0202124));
        panel.setVisibility(View.GONE);

        LinearLayout header = new LinearLayout(application);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);
        header.setPadding(pad, dp(6), dp(4), dp(6));

        TextView title = new TextView(application);
        title.setText("碰撞体");
        title.setTextColor(Color.WHITE);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        title.setLayoutParams(new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        header.addView(title);

        TextView reload = new TextView(application);
        reload.setText("刷新");
        reload.setTextColor(0xFF7FD1FF);
        reload.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        reload.setPadding(pad, dp(4), pad, dp(4));
        reload.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                refresh();
            }
        });
        header.addView(reload);

        TextView collapse = new TextView(application);
        collapse.setText("收起");
        collapse.setTextColor(0xFFB9BEC6);
        collapse.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        collapse.setPadding(pad, dp(4), pad, dp(4));
        collapse.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                setExpanded(false);
            }
        });
        header.addView(collapse);
        panel.addView(header, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        status = new TextView(application);
        status.setTextColor(0xFFFFD166);
        status.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        status.setPadding(pad, 0, pad, dp(4));
        panel.addView(status, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        output = new TextView(application);
        output.setTextColor(0xFFE6E9EE);
        output.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        output.setTypeface(Typeface.MONOSPACE);
        output.setTextIsSelectable(true);
        output.setPadding(pad, 0, pad, dp(4));

        ScrollView scroll = new ScrollView(application);
        scroll.addView(output, new ScrollView.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        panel.addView(scroll, new LinearLayout.LayoutParams(
                dp(340), dp(400)));

        installDrag(header);
        root.addView(panel, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
    }

    static CfxfOverlay install(Application application) {
        CfxfOverlay overlay = new CfxfOverlay(application);
        application.registerActivityLifecycleCallbacks(overlay.lifecycleCallbacks);
        overlay.attach();
        // 收起状态也先抓一次，让小胶囊直接带上刚体数；之后只有展开时才定时刷新。
        overlay.refresh();
        return overlay;
    }

    // ---------------------------------------------------------------- 挂载 / 卸载

    private void attach() {
        if (attachedSystem || attachedDecor) {
            return;
        }
        if (canUseSystemOverlay() && attachSystem()) {
            return;
        }
        attachDecor();
    }

    private boolean canUseSystemOverlay() {
        try {
            return Settings.canDrawOverlays(application);
        } catch (Throwable error) {
            Log.w(TAG, "canDrawOverlays failed", error);
            return false;
        }
    }

    private boolean attachSystem() {
        if (attachedSystem) {
            return true;
        }
        if (windowManager == null) {
            return false;
        }
        detachDecor();
        try {
            windowManager.addView(root, createSystemParams());
            attachedSystem = true;
            return true;
        } catch (Throwable error) {
            Log.w(TAG, "add system overlay failed", error);
            attachedSystem = false;
            return false;
        }
    }

    private WindowManager.LayoutParams createSystemParams() {
        int type = Build.VERSION.SDK_INT >= Build.VERSION_CODES.O
                ? WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY
                : WindowManager.LayoutParams.TYPE_PHONE;
        int flags = WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
                | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
                | WindowManager.LayoutParams.FLAG_HARDWARE_ACCELERATED;
        WindowManager.LayoutParams params = new WindowManager.LayoutParams(
                WindowManager.LayoutParams.WRAP_CONTENT,
                WindowManager.LayoutParams.WRAP_CONTENT,
                type, flags, PixelFormat.TRANSLUCENT);
        params.gravity = Gravity.TOP | Gravity.START;
        params.x = offsetX;
        params.y = offsetY;
        return params;
    }

    private boolean attachDecor() {
        Activity activity = activityRef.get();
        if (activity == null || activity.isFinishing()) {
            return false;
        }
        ViewGroup content = activity.findViewById(android.R.id.content);
        if (content == null) {
            return false;
        }
        removeFromParent();
        FrameLayout.LayoutParams params = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        params.gravity = Gravity.TOP | Gravity.START;
        params.leftMargin = offsetX;
        params.topMargin = offsetY;
        content.addView(root, params);
        attachedDecor = true;
        return true;
    }

    private void detachDecor() {
        if (!attachedDecor) {
            return;
        }
        removeFromParent();
        attachedDecor = false;
    }

    private void removeFromParent() {
        ViewParent parent = root.getParent();
        if (parent instanceof ViewGroup) {
            ((ViewGroup) parent).removeView(root);
        }
    }

    // ---------------------------------------------------------------- 交互

    private void setExpanded(boolean value) {
        expanded = value;
        panel.setVisibility(value ? View.VISIBLE : View.GONE);
        compactView.setVisibility(value ? View.GONE : View.VISIBLE);
        mainHandler.removeCallbacks(refreshTask);
        if (value) {
            refresh();
            mainHandler.postDelayed(refreshTask, REFRESH_INTERVAL_MS);
        }
    }

    private void refresh() {
        if (refreshing) {
            return;
        }
        refreshing = true;
        status.setText(lastText.isEmpty() ? "读取中…" : "刷新中…");
        worker.post(new Runnable() {
            @Override
            public void run() {
                String text;
                try {
                    text = NativeBridge.native_capture(MAX_BODIES);
                } catch (Throwable error) {
                    Log.e(TAG, "capture failed", error);
                    text = "读取失败：" + error;
                }
                final String result = text == null ? "读取失败：native 返回空" : text;
                mainHandler.post(new Runnable() {
                    @Override
                    public void run() {
                        refreshing = false;
                        applyText(result);
                    }
                });
            }
        });
    }

    private void applyText(String text) {
        lastText = text;
        output.setText(text);
        status.setText(summary(text));
        compactLabel.setText("碰撞 · " + summary(text));
    }

    /** 摘要：优先带「刚体」的统计行，其次首个非空行（失败时就是状态行）。 */
    private static String summary(String text) {
        String first = "";
        for (String line : text.split("\n")) {
            final String trimmed = line.trim();
            if (trimmed.isEmpty()) {
                continue;
            }
            if (trimmed.contains("刚体")) {
                return trimmed;
            }
            if (first.isEmpty()) {
                first = trimmed;
            }
        }
        return first.isEmpty() ? "无数据" : first;
    }

    /**
     * 拖动：按下时记下手指起点与窗口原点，移动超过 slop 才真正跟着走。
     *
     * <p>这里刻意消费 DOWN（否则非 clickable 的容器收不到后续 MOVE/UP），
     * 因此「没移动就抬手」时自己补一次 {@code performClick}，让点击展开依然生效。</p>
     */
    private void installDrag(View view) {
        final int slop = ViewConfiguration.get(application).getScaledTouchSlop();
        final float[] start = new float[2];
        final int[] origin = new int[2];
        final boolean[] dragging = new boolean[1];
        view.setOnTouchListener(new View.OnTouchListener() {
            @Override
            public boolean onTouch(View v, MotionEvent event) {
                switch (event.getActionMasked()) {
                    case MotionEvent.ACTION_DOWN:
                        start[0] = event.getRawX();
                        start[1] = event.getRawY();
                        origin[0] = offsetX;
                        origin[1] = offsetY;
                        dragging[0] = false;
                        return true;
                    case MotionEvent.ACTION_MOVE: {
                        final float dx = event.getRawX() - start[0];
                        final float dy = event.getRawY() - start[1];
                        if (!dragging[0] && Math.abs(dx) < slop && Math.abs(dy) < slop) {
                            return true;
                        }
                        dragging[0] = true;
                        moveTo(origin[0] + dx, origin[1] + dy);
                        return true;
                    }
                    case MotionEvent.ACTION_UP:
                        if (!dragging[0]) {
                            v.performClick();
                        }
                        return true;
                    default:
                        return true;
                }
            }
        });
    }

    /** 移动到新的左上角位置；系统窗口与容器模式共用同一组偏移。 */
    private void moveTo(float x, float y) {
        offsetX = Math.max(0, Math.round(x));
        offsetY = Math.max(0, Math.round(y));
        if (attachedSystem && windowManager != null) {
            Object layoutParams = root.getLayoutParams();
            if (layoutParams instanceof WindowManager.LayoutParams) {
                WindowManager.LayoutParams params = (WindowManager.LayoutParams) layoutParams;
                params.x = offsetX;
                params.y = offsetY;
                try {
                    windowManager.updateViewLayout(root, params);
                } catch (Throwable error) {
                    Log.w(TAG, "move overlay failed", error);
                }
            }
            return;
        }
        root.setTranslationX(offsetX);
        root.setTranslationY(offsetY);
    }

    // ---------------------------------------------------------------- 小工具

    private int dp(int value) {
        return Math.round(value * application.getResources().getDisplayMetrics().density);
    }

    private static GradientDrawable rounded(int radius, int color) {
        GradientDrawable drawable = new GradientDrawable();
        drawable.setShape(GradientDrawable.RECTANGLE);
        drawable.setCornerRadius(radius);
        drawable.setColor(color);
        return drawable;
    }
}
