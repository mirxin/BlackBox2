package xin.micro.blackboxa.util;

import android.Manifest;
import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.Build;
import android.os.Environment;
import android.provider.Settings;
import android.text.TextUtils;
import android.util.Log;

import androidx.core.app.ActivityCompat;
import androidx.core.content.ContextCompat;

import java.io.File;
import java.io.FileWriter;
import java.io.IOException;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;

public final class LogFileHelper {
    private static final String TAG = "MicroLogX";
    private static final String DIR = "blackbox";
    public static final int REQUEST_CODE_WRITE_EXTERNAL = 1001;

    private LogFileHelper() {
    }

    public static File ensureDir(Context context) {
        if (!hasStoragePermission(context)) {
            Log.e(TAG, "permission not granted , now request it");
            requestStoragePermission(context);
            return null;
        }

        File sd = Environment.getExternalStorageDirectory();
        File dir = new File(sd, DIR);
        if (!dir.exists() && !dir.mkdirs()) {
            Log.e(TAG, "Failed to create directory: " + dir.getAbsolutePath());
            return null;
        }
        return dir;
    }

    public static String formatFileName(String appName, int pid) {
        String name = TextUtils.isEmpty(appName) ? "unknown" : appName.replace('/', '_');
        return name + "-" + pid + ".log";
    }

    public static void writeLog(Context context, String appName, int pid, String message) {
        File dir = ensureDir(context);
        if (dir == null) {
            Log.e(TAG, "Cannot write log: directory is null");
            return;
        }

        File file = new File(dir, formatFileName(appName, pid));
        try {
            FileWriter fw = new FileWriter(file, true);
            SimpleDateFormat sdf = new SimpleDateFormat("yyyy-MM-dd HH:mm:ss.SSS", Locale.getDefault());
            fw.append(sdf.format(new Date()));
            fw.append(" ");
            fw.append(message);
            fw.append("\n");
            fw.flush();
            fw.close();
        } catch (IOException e) {
            Log.e(TAG, "Failed to write log to file: " + file.getAbsolutePath(), e);
        } catch (Exception e) {
            Log.e(TAG, "Unexpected error while writing log", e);
        }
    }

    private static boolean hasStoragePermission(Context context) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            try {
                return Environment.isExternalStorageManager();
            } catch (Exception e) {
                Log.e(TAG, "Failed to check external storage manager permission", e);
                return false;
            }
        }
        return ContextCompat.checkSelfPermission(context, Manifest.permission.WRITE_EXTERNAL_STORAGE)
                == android.content.pm.PackageManager.PERMISSION_GRANTED;
    }

    private static void requestStoragePermission(Context context) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            try {
                Intent intent = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION);
                intent.setData(Uri.parse("package:" + context.getPackageName()));
                if (context instanceof Activity) {
                    ((Activity) context).startActivity(intent);
                } else {
                    intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                    context.startActivity(intent);
                }
            } catch (Exception e) {
                Log.e(TAG, "Failed to start manage all files access permission", e);
                try {
                    Intent intent = new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION);
                    intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                    context.startActivity(intent);
                } catch (Exception e2) {
                    Log.e(TAG, "Failed to start fallback file access permission", e2);
                }
            }
        } else if (context instanceof Activity) {
            ActivityCompat.requestPermissions(
                    (Activity) context,
                    new String[]{Manifest.permission.WRITE_EXTERNAL_STORAGE},
                    REQUEST_CODE_WRITE_EXTERNAL
            );
        } else {
            Log.e(TAG, "Cannot request storage permission: context is not Activity");
        }
    }
}
