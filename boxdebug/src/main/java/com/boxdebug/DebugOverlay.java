package com.boxdebug;

import android.app.Activity;
import android.content.Context;
import android.graphics.PixelFormat;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.util.Log;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.lang.ref.WeakReference;

/**
 * 悬浮调试面板。
 *
 * <p>优先使用 {@code TYPE_APPLICATION_OVERLAY} 系统悬浮窗；访客没有
 * {@code SYSTEM_ALERT_WINDOW} 权限时，退化为把面板加进当前 Activity 的
 * DecorView 顶层。两种方式都只需要一个声明的 View，不会额外创建 Activity。</p>
 */
final class DebugOverlay {
    private static final String TAG = "BoxDebug";

    private static final int COLOR_BACKGROUND = 0xE61E1E1E;
    private static final int COLOR_ACCENT = 0xFF4CAF50;
    private static final int COLOR_TEXT = 0xFFF5F5F5;
    private static final int COLOR_HINT = 0xFFB0BEC5;

    private final Context appContext;
    private final Handler mainHandler = new Handler(Looper.getMainLooper());

    private View panel;
    private TextView statusView;
    private WindowManager windowManager;
    private boolean systemOverlay;
    private WeakReference<Activity> decorHost = new WeakReference<>(null);
    private boolean visible;

    DebugOverlay(Context appContext) {
        this.appContext = appContext;
    }

    void show(Activity activity) {
        visible = true;
        runOnUi(() -> showInternal(activity));
    }

    void hide() {
        visible = false;
        runOnUi(this::hideInternal);
    }

    void onActivityResumed(Activity activity) {
        runOnUi(() -> {
            if (!visible || panel == null || systemOverlay) {
                return;
            }
            Activity host = decorHost.get();
            if (host == null) {
                ensureAttached(activity);
            } else if (host != activity) {
                detachPanel();
                ensureAttached(activity);
            }
        });
    }

    void onActivityDestroyed(Activity activity) {
        runOnUi(() -> {
            if (decorHost.get() == activity) {
                detachPanel();
            }
        });
    }

    // ---------------------------------------------------------------
    // Show / hide animation
    // ---------------------------------------------------------------

    private void showInternal(Activity activity) {
        ensureAttached(activity);
        View view = panel;
        if (view == null) {
            return;
        }
        if (statusView != null) {
            statusView.setText("状态: 显示");
        }
        view.animate().cancel();
        view.setVisibility(View.VISIBLE);
        view.setAlpha(0f);
        view.setScaleX(0.92f);
        view.setScaleY(0.92f);
        view.animate()
                .alpha(1f)
                .scaleX(1f)
                .scaleY(1f)
                .setDuration(160L)
                .start();
    }

    private void hideInternal() {
        View view = panel;
        if (view == null) {
            return;
        }
        if (statusView != null) {
            statusView.setText("状态: 隐藏");
        }
        view.animate().cancel();
        view.animate()
                .alpha(0f)
                .scaleX(0.92f)
                .scaleY(0.92f)
                .setDuration(120L)
                .withEndAction(() -> {
                    View current = panel;
                    if (!visible && current != null) {
                        current.setVisibility(View.GONE);
                        current.setAlpha(1f);
                        current.setScaleX(1f);
                        current.setScaleY(1f);
                    }
                })
                .start();
    }

    // ---------------------------------------------------------------
    // Attach / detach
    // ---------------------------------------------------------------

    private void ensureAttached(Activity activity) {
        if (panel == null) {
            panel = buildPanel();
        }
        if (panel.getParent() != null) {
            if (systemOverlay) {
                return;
            }
            Activity host = decorHost.get();
            if (host == activity || activity == null) {
                return;
            }
            detachPanel();
        }
        if (tryAttachSystemOverlay()) {
            return;
        }
        if (activity != null) {
            attachToDecor(activity);
        }
    }

    private boolean tryAttachSystemOverlay() {
        try {
            if (!Settings.canDrawOverlays(appContext)) {
                return false;
            }
            WindowManager manager = (WindowManager) appContext.getSystemService(Context.WINDOW_SERVICE);
            if (manager == null) {
                return false;
            }
            int type = Build.VERSION.SDK_INT >= Build.VERSION_CODES.O
                    ? WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY
                    : WindowManager.LayoutParams.TYPE_PHONE;
            WindowManager.LayoutParams params = new WindowManager.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT,
                    type,
                    WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
                            | WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL
                            | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN,
                    PixelFormat.TRANSLUCENT);
            params.gravity = Gravity.TOP | Gravity.END;
            params.x = dp(12);
            params.y = dp(48);
            manager.addView(panel, params);
            windowManager = manager;
            systemOverlay = true;
            Log.i(TAG, "Overlay attached as system window");
            return true;
        } catch (Throwable error) {
            Log.w(TAG, "System overlay unavailable, falling back to activity decor", error);
            return false;
        }
    }

    private void attachToDecor(Activity activity) {
        if (activity == null || activity.isFinishing()) {
            return;
        }
        try {
            View decorView = activity.getWindow().getDecorView();
            if (!(decorView instanceof ViewGroup)) {
                return;
            }
            ViewGroup decor = (ViewGroup) decorView;
            ViewGroup.LayoutParams params;
            if (decor instanceof FrameLayout) {
                FrameLayout.LayoutParams frameParams = new FrameLayout.LayoutParams(
                        ViewGroup.LayoutParams.WRAP_CONTENT,
                        ViewGroup.LayoutParams.WRAP_CONTENT);
                frameParams.gravity = Gravity.TOP | Gravity.END;
                frameParams.topMargin = dp(48);
                frameParams.rightMargin = dp(12);
                params = frameParams;
            } else {
                params = new ViewGroup.LayoutParams(
                        ViewGroup.LayoutParams.WRAP_CONTENT,
                        ViewGroup.LayoutParams.WRAP_CONTENT);
            }
            if (panel.getParent() instanceof ViewGroup) {
                ((ViewGroup) panel.getParent()).removeView(panel);
            }
            decor.addView(panel, params);
            panel.setVisibility(visible ? View.VISIBLE : View.GONE);
            panel.setAlpha(1f);
            decorHost = new WeakReference<>(activity);
            systemOverlay = false;
            Log.i(TAG, "Overlay attached to activity decor");
        } catch (Throwable error) {
            Log.e(TAG, "Unable to attach overlay to activity decor", error);
        }
    }

    private void detachPanel() {
        View view = panel;
        if (view == null) {
            return;
        }
        try {
            if (systemOverlay && windowManager != null) {
                windowManager.removeView(view);
            } else if (view.getParent() instanceof ViewGroup) {
                ((ViewGroup) view.getParent()).removeView(view);
            }
        } catch (Throwable error) {
            Log.w(TAG, "Unable to detach overlay", error);
        }
        windowManager = null;
        systemOverlay = false;
        decorHost = new WeakReference<>(null);
    }

    // ---------------------------------------------------------------
    // View
    // ---------------------------------------------------------------

    private View buildPanel() {
        LinearLayout root = new LinearLayout(appContext);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(14), dp(10), dp(14), dp(10));
        root.setClickable(false);
        root.setFocusable(false);
        root.setElevation(dp(8));

        GradientDrawable background = new GradientDrawable();
        background.setColor(COLOR_BACKGROUND);
        background.setCornerRadius(dp(10));
        background.setStroke(dp(1), COLOR_ACCENT);
        root.setBackground(background);

        TextView title = new TextView(appContext);
        title.setText("BoxDebug");
        title.setTextColor(COLOR_ACCENT);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        title.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        root.addView(title);

        TextView hint = new TextView(appContext);
        hint.setText("音量+ 显示  /  音量- 隐藏");
        hint.setTextColor(COLOR_HINT);
        hint.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        LinearLayout.LayoutParams hintParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        hintParams.topMargin = dp(3);
        root.addView(hint, hintParams);

        TextView status = new TextView(appContext);
        status.setText("状态: 隐藏");
        status.setTextColor(COLOR_TEXT);
        status.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        LinearLayout.LayoutParams statusParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        statusParams.topMargin = dp(3);
        root.addView(status, statusParams);
        statusView = status;

        root.setAlpha(1f);
        root.setVisibility(visible ? View.VISIBLE : View.GONE);
        return root;
    }

    // ---------------------------------------------------------------
    // Utils
    // ---------------------------------------------------------------

    private int dp(int value) {
        return Math.round(value * appContext.getResources().getDisplayMetrics().density);
    }

    private void runOnUi(Runnable action) {
        Runnable safeAction = () -> {
            try {
                action.run();
            } catch (Throwable error) {
                Log.e(TAG, "Overlay action failed", error);
            }
        };
        if (Looper.myLooper() == Looper.getMainLooper()) {
            safeAction.run();
        } else {
            mainHandler.post(safeAction);
        }
    }
}
