package com.boxdebug;

import android.app.Activity;
import android.app.Application;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.os.Build;
import android.os.Bundle;
import android.os.SystemClock;
import android.util.Log;
import android.view.KeyEvent;

import java.lang.ref.WeakReference;
import java.lang.reflect.Method;

import xin.micro.blackbox.lsplant.HookCallback;
import xin.micro.blackbox.lsplant.HookHandle;
import xin.micro.blackbox.lsplant.LSPlantHook;

/**
 * 每个访客进程一份的调试会话。
 *
 * <p>音量键有两条监听链路：</p>
 * <ol>
 *   <li>主链路：用 LSPlant hook {@code Activity.dispatchKeyEvent}，能精确区分
 *       音量上/下键，并且在音量已经到顶/到底时仍然有效。</li>
 *   <li>兜底链路：动态注册 {@code VOLUME_CHANGED_ACTION} 广播。部分游戏/自绘
 *       Activity 会覆写 {@code dispatchKeyEvent} 且不调用 super，此时主链路看不到
 *       事件，但系统音量变化广播仍然会到达。两条链路同时触发时用时间戳去重。</li>
 * </ol>
 */
final class DebugSession implements Application.ActivityLifecycleCallbacks {
    private static final String TAG = "BoxDebug";
    private static final long DUPLICATE_KEY_WINDOW_MS = 500L;

    // 这几个字段在 android.jar 里是 @hide，编译期不可见，不能写成 AudioManager.XXX。
    // 运行期隐藏 API 访问已由 BlackBox 的 HiddenApiBypass / native hidden-api 策略放行；
    // 这里直接使用 framework 的字符串值。
    private static final String ACTION_VOLUME_CHANGED = "android.media.VOLUME_CHANGED_ACTION";
    private static final String EXTRA_VOLUME_STREAM_VALUE =
            "android.media.EXTRA_VOLUME_STREAM_VALUE";
    private static final String EXTRA_PREV_VOLUME_STREAM_VALUE =
            "android.media.EXTRA_PREV_VOLUME_STREAM_VALUE";

    private static DebugSession sInstance;

    private final Application application;
    private final DebugOverlay overlay;
    private final BroadcastReceiver volumeReceiver;
    private WeakReference<Activity> resumedActivity = new WeakReference<>(null);

    private long lastKeyEventAt;

    private DebugSession(Application application) {
        this.application = application;
        this.overlay = new DebugOverlay(application);
        this.volumeReceiver = new VolumeChangeReceiver();
    }

    static void install(Application application) {
        if (application == null) {
            return;
        }
        synchronized (DebugSession.class) {
            if (sInstance != null) {
                return;
            }
            DebugSession session = new DebugSession(application);
            sInstance = session;
            application.registerActivityLifecycleCallbacks(session);
            session.installVolumeKeyHook();
            session.registerVolumeChangeReceiver();
            Log.i(TAG, "BoxDebug installed in " + application.getPackageName());
        }
    }

    /**
     * 主链路：hook Activity.dispatchKeyEvent(KeyEvent)。
     *
     * <p>不消费音量键，只观察，然后照常调用原方法，避免影响访客自身的音量调节。</p>
     */
    private void installVolumeKeyHook() {
        try {
            Method target = Activity.class.getDeclaredMethod("dispatchKeyEvent", KeyEvent.class);
            if (LSPlantHook.isHooked(target)) {
                Log.i(TAG, "Activity.dispatchKeyEvent already hooked");
                return;
            }
            LSPlantHook.hookMethod(target, new HookCallback() {
                @Override
                public Object onHooked(HookHandle handle, Object receiver, Object[] args) throws Throwable {
                    if (receiver instanceof Activity && args != null && args.length > 0
                            && args[0] instanceof KeyEvent) {
                        onVolumeKey((Activity) receiver, (KeyEvent) args[0]);
                    }
                    return handle.invokeOriginal(receiver, args);
                }
            });
            Log.i(TAG, "Hooked Activity.dispatchKeyEvent for volume keys");
        } catch (Throwable error) {
            Log.e(TAG, "Unable to hook Activity.dispatchKeyEvent, using volume broadcast only", error);
        }
    }

    private void onVolumeKey(Activity activity, KeyEvent event) {
        if (event.getAction() != KeyEvent.ACTION_DOWN || event.getRepeatCount() != 0) {
            return;
        }
        int keyCode = event.getKeyCode();
        if (keyCode != KeyEvent.KEYCODE_VOLUME_UP && keyCode != KeyEvent.KEYCODE_VOLUME_DOWN) {
            return;
        }
        lastKeyEventAt = SystemClock.uptimeMillis();
        if (keyCode == KeyEvent.KEYCODE_VOLUME_UP) {
            Log.i(TAG, "Volume up -> show overlay");
            overlay.show(activity);
        } else {
            Log.i(TAG, "Volume down -> hide overlay");
            overlay.hide();
        }
    }

    /**
     * 兜底链路：系统音量变化广播。
     *
     * <p>只在没有刚刚收到音量键事件时处理，避免主链路和广播各触发一次。</p>
     */
    private void registerVolumeChangeReceiver() {
        try {
            IntentFilter filter = new IntentFilter(ACTION_VOLUME_CHANGED);
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                // VOLUME_CHANGED_ACTION 是系统受保护广播，使用 EXPORTED 确保系统可以投递；
                // 普通应用无法伪造这个 action。
                application.registerReceiver(volumeReceiver, filter, Context.RECEIVER_EXPORTED);
            } else {
                application.registerReceiver(volumeReceiver, filter);
            }
            Log.i(TAG, "Registered VOLUME_CHANGED_ACTION fallback receiver");
        } catch (Throwable error) {
            Log.e(TAG, "Unable to register volume change receiver", error);
        }
    }

    private final class VolumeChangeReceiver extends BroadcastReceiver {
        @Override
        public void onReceive(Context context, Intent intent) {
            if (intent == null || !ACTION_VOLUME_CHANGED.equals(intent.getAction())) {
                return;
            }
            if (SystemClock.uptimeMillis() - lastKeyEventAt < DUPLICATE_KEY_WINDOW_MS) {
                return;
            }
            int current = intent.getIntExtra(EXTRA_VOLUME_STREAM_VALUE, -1);
            int previous = intent.getIntExtra(EXTRA_PREV_VOLUME_STREAM_VALUE, -1);
            if (current < 0 || previous < 0 || current == previous) {
                return;
            }
            Activity activity = resumedActivity.get();
            if (current > previous) {
                // 只有访客界面在前台时才响应广播，避免在别的应用里调音量时弹出浮窗。
                if (activity == null || activity.isFinishing()) {
                    return;
                }
                Log.i(TAG, "Volume changed up -> show overlay");
                overlay.show(activity);
            } else {
                Log.i(TAG, "Volume changed down -> hide overlay");
                overlay.hide();
            }
        }
    }

    // ---------------------------------------------------------------
    // Activity lifecycle
    // ---------------------------------------------------------------

    @Override
    public void onActivityCreated(Activity activity, Bundle savedInstanceState) {
    }

    @Override
    public void onActivityStarted(Activity activity) {
    }

    @Override
    public void onActivityResumed(Activity activity) {
        resumedActivity = new WeakReference<>(activity);
        overlay.onActivityResumed(activity);
    }

    @Override
    public void onActivityPaused(Activity activity) {
        Activity resumed = resumedActivity.get();
        if (resumed == activity) {
            resumedActivity.clear();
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
        overlay.onActivityDestroyed(activity);
        Activity resumed = resumedActivity.get();
        if (resumed == activity) {
            resumedActivity.clear();
        }
    }
}
