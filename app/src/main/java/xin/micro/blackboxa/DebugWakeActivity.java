package xin.micro.blackboxa;

import android.app.Activity;
import android.app.KeyguardManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.WindowManager;

/**
 * 调试用：被 ControlApiReceiver 的 wake 命令拉起，负责点亮屏幕并尝试解除无密码锁屏，
 * 随后立即结束，把前台让回虚拟应用。只有命令行控制入口会启动它。
 */
public class DebugWakeActivity extends Activity {
    private static final String TAG = "DebugWake";

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O_MR1) {
            setShowWhenLocked(true);
            setTurnScreenOn(true);
        } else {
            getWindow().addFlags(WindowManager.LayoutParams.FLAG_SHOW_WHEN_LOCKED
                    | WindowManager.LayoutParams.FLAG_TURN_SCREEN_ON
                    | WindowManager.LayoutParams.FLAG_DISMISS_KEYGUARD);
        }
        final boolean keep = getIntent().getBooleanExtra("keep", false);
        if (keep) {
            getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        }
        try {
            KeyguardManager keyguard = (KeyguardManager) getSystemService(KEYGUARD_SERVICE);
            if (keyguard != null && Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                keyguard.requestDismissKeyguard(this,
                        new KeyguardManager.KeyguardDismissCallback() {
                            @Override
                            public void onDismissSucceeded() {
                                Log.i(TAG, "keyguard dismissed");
                            }

                            @Override
                            public void onDismissError() {
                                Log.i(TAG, "keyguard dismiss error");
                            }

                            @Override
                            public void onDismissCancelled() {
                                Log.i(TAG, "keyguard dismiss cancelled");
                            }
                        });
            }
        } catch (Throwable error) {
            Log.w(TAG, "requestDismissKeyguard failed", error);
        }
        if (!keep) {
            new Handler(Looper.getMainLooper()).postDelayed(new Runnable() {
                @Override
                public void run() {
                    finish();
                }
            }, 800);
        }
        final String launchPackage = getIntent().getStringExtra("launch_package");
        if (launchPackage != null && !launchPackage.isEmpty()) {
            new Handler(Looper.getMainLooper()).postDelayed(new Runnable() {
                @Override
                public void run() {
                    try {
                        android.content.Intent launch = getPackageManager()
                                .getLaunchIntentForPackage(launchPackage);
                        if (launch != null) {
                            launch.addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK);
                            startActivity(launch);
                            Log.i(TAG, "launched real package: " + launchPackage);
                        } else {
                            Log.w(TAG, "no launch intent for: " + launchPackage);
                        }
                    } catch (Throwable error) {
                        Log.w(TAG, "launch real package failed", error);
                    }
                }
            }, 300);
        }
    }
}
