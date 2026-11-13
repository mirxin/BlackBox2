package com.boxdebug.floating;

import android.app.Activity;
import android.app.Application;
import android.content.Context;
import android.graphics.PixelFormat;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.util.Log;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.ViewParent;
import android.view.WindowManager;

import com.boxdebug.core.ClassSearch;
import com.boxdebug.core.HookRegistry;
import com.boxdebug.core.MemorySearch;
import com.boxdebug.core.NativeDebug;
import com.boxdebug.core.Storage;
import com.boxdebug.layout.DebugPanel;

import java.lang.ref.WeakReference;

/**
 * 全屏调试浮窗。
 *
 * <p>优先使用 {@code TYPE_APPLICATION_OVERLAY} 系统悬浮窗；没有悬浮窗权限时退回当前 Activity
 * 的 content 容器。两种方式下浮窗都铺满可用区域并且可点击，触摸不会穿透到下层的游戏 / 应用。</p>
 */
public final class DebugOverlay {

    private static final String TAG = "BoxDebugOverlay";

    private final Application application;
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private final WindowManager windowManager;
    private final DebugPanel panel;

    private WeakReference<Activity> activityRef = new WeakReference<>(null);
    private boolean visible;
    private boolean attachedSystem;
    private boolean attachedDecor;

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
                    if (!visible || attachedSystem) {
                        return;
                    }
                    if (attachedDecor) {
                        ViewGroup content = activity.findViewById(android.R.id.content);
                        if (content != null && panel.getParent() == content) {
                            return;
                        }
                    }
                    attachDecor();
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
                    if (activityRef.get() != activity) {
                        return;
                    }
                    activityRef.clear();
                    if (visible && !attachedSystem) {
                        visible = false;
                        detach();
                    }
                }
            };

    public DebugOverlay(Application application, Storage storage, ClassSearch classSearch,
                        HookRegistry hooks, NativeDebug nativeDebug, MemorySearch memorySearch) {
        this.application = application;
        this.windowManager = (WindowManager) application.getSystemService(
                Context.WINDOW_SERVICE);
        this.panel = new DebugPanel(application, storage, classSearch, hooks, nativeDebug,
                memorySearch, this::hide);
        this.panel.setFocusableInTouchMode(true);
        this.panel.setOnKeyListener((view, keyCode, event) -> {
            if (keyCode == KeyEvent.KEYCODE_BACK && event.getAction() == KeyEvent.ACTION_UP) {
                return panel.onBack();
            }
            return false;
        });
        application.registerActivityLifecycleCallbacks(lifecycleCallbacks);
    }

    /** 显示全屏浮窗。可以在任意线程调用。 */
    public void show() {
        if (Looper.myLooper() != Looper.getMainLooper()) {
            mainHandler.post(this::show);
            return;
        }
        if (visible) {
            return;
        }
        if (canUseSystemOverlay() && attachSystem()) {
            reveal();
            return;
        }
        if (!attachDecor()) {
            Log.w(TAG, "no system overlay permission and no resumed Activity");
            return;
        }
        reveal();
    }

    /** 隐藏全屏浮窗。可以在任意线程调用。 */
    public void hide() {
        if (Looper.myLooper() != Looper.getMainLooper()) {
            mainHandler.post(this::hide);
            return;
        }
        if (!visible) {
            return;
        }
        visible = false;
        panel.onHidden();
        panel.animate().cancel();
        panel.animate()
                .alpha(0f)
                .setDuration(120)
                .withEndAction(this::detach)
                .start();
    }

    public boolean isVisible() {
        return visible;
    }

    private void reveal() {
        visible = true;
        panel.animate().cancel();
        panel.setAlpha(0f);
        panel.setVisibility(View.VISIBLE);
        panel.onShown();
        panel.animate().alpha(1f).setDuration(160).start();
        panel.requestFocus();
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
            windowManager.addView(panel, createSystemParams());
            attachedSystem = true;
            return true;
        } catch (Throwable error) {
            attachedSystem = false;
            Log.w(TAG, "add system overlay failed", error);
            return false;
        }
    }

    private WindowManager.LayoutParams createSystemParams() {
        int type = Build.VERSION.SDK_INT >= Build.VERSION_CODES.O
                ? WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY
                : WindowManager.LayoutParams.TYPE_PHONE;
        int flags = WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
                | WindowManager.LayoutParams.FLAG_HARDWARE_ACCELERATED;
        WindowManager.LayoutParams params = new WindowManager.LayoutParams(
                WindowManager.LayoutParams.MATCH_PARENT,
                WindowManager.LayoutParams.MATCH_PARENT,
                type,
                flags,
                PixelFormat.TRANSLUCENT);
        params.gravity = Gravity.TOP | Gravity.START;
        // 不要加 FLAG_NOT_FOCUSABLE：搜索框需要输入法和返回键。
        params.softInputMode = WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE
                | WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_HIDDEN;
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
        content.addView(panel, new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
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
        ViewParent parent = panel.getParent();
        if (parent instanceof ViewGroup) {
            ((ViewGroup) parent).removeView(panel);
        }
    }

    private void detach() {
        panel.animate().cancel();
        if (attachedSystem && windowManager != null) {
            try {
                windowManager.removeView(panel);
            } catch (Throwable error) {
                Log.w(TAG, "remove system overlay failed", error);
            }
        }
        attachedSystem = false;
        attachedDecor = false;
        removeFromParent();
        panel.setVisibility(View.GONE);
    }

    public void destroy() {
        application.unregisterActivityLifecycleCallbacks(lifecycleCallbacks);
        visible = false;
        detach();
    }
}
