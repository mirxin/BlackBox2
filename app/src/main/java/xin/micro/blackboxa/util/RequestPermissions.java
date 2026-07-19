package xin.micro.blackboxa.util;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.net.Uri;
import android.os.Build;
import android.provider.Settings;

import androidx.activity.result.ActivityResultLauncher;
import androidx.activity.result.contract.ActivityResultContracts;
import androidx.appcompat.app.AlertDialog;
import androidx.core.content.ContextCompat;
import androidx.fragment.app.FragmentActivity;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

public final class RequestPermissions {
    private static final String[] DEFAULT_PERMISSIONS = new String[]{
            Manifest.permission.WRITE_EXTERNAL_STORAGE,
            Manifest.permission.READ_EXTERNAL_STORAGE
    };

    private RequestPermissions() {
    }

    public static void requestIfNeeded(FragmentActivity activity, Callback callback) {
        requestIfNeeded(activity, DEFAULT_PERMISSIONS, false, callback);
    }

    public static void requestIfNeeded(FragmentActivity activity, boolean requireAllGranted, Callback callback) {
        requestIfNeeded(activity, DEFAULT_PERMISSIONS, requireAllGranted, callback);
    }

    public static void requestIfNeeded(FragmentActivity activity, String[] permissions, boolean requireAllGranted, Callback callback) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            try {
                if (android.os.Environment.isExternalStorageManager()) {
                    if (callback != null) {
                        callback.onComplete(true);
                    }
                    return;
                }
            } catch (Exception ignored) {
            }

            AlertDialog.Builder builder = new AlertDialog.Builder(activity)
                    .setTitle("需要存储权限")
                    .setMessage("为了写入日志，需要允许“所有文件访问”。请授权，否则应用将退出。")
                    .setPositiveButton("去设置", (dialog, which) -> {
                        try {
                            Intent intent = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION);
                            intent.setData(Uri.parse("package:" + activity.getPackageName()));
                            activity.startActivity(intent);
                        } catch (Exception e) {
                            Intent intent = new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION);
                            intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                            activity.startActivity(intent);
                        }
                    });

            if (requireAllGranted) {
                builder.setNegativeButton("退出", (dialog, which) -> {
                    try {
                        activity.finishAffinity();
                    } catch (Exception ignored) {
                    }
                    System.exit(0);
                });
            } else {
                builder.setNegativeButton("取消", (dialog, which) -> dialog.dismiss());
            }

            builder.show();
            if (callback != null) {
                callback.onComplete(false);
            }
            return;
        }

        List<String> needed = new ArrayList<>();
        for (String permission : permissions) {
            if (ContextCompat.checkSelfPermission(activity, permission) != android.content.pm.PackageManager.PERMISSION_GRANTED) {
                needed.add(permission);
            }
        }

        if (needed.isEmpty()) {
            if (callback != null) {
                callback.onComplete(true);
            }
            return;
        }

        String launcherKey = "request_permissions_" + System.currentTimeMillis();
        ActivityResultLauncher<String[]> launcher = activity.getActivityResultRegistry()
                .register(launcherKey, new ActivityResultContracts.RequestMultiplePermissions(), results -> {
                    boolean allGranted = true;
                    for (Boolean granted : results.values()) {
                        if (!granted) {
                            allGranted = false;
                            break;
                        }
                    }
                    if (!allGranted && requireAllGranted) {
                        try {
                            activity.finishAffinity();
                        } catch (Exception ignored) {
                        }
                        System.exit(0);
                    }
                    if (callback != null) {
                        callback.onComplete(allGranted);
                    }
                });

        launcher.launch(needed.toArray(new String[0]));
    }

    public interface Callback {
        void onComplete(boolean granted);
    }
}
