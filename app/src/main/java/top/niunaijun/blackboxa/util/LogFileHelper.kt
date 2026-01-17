package top.niunaijun.blackboxa.util

import android.Manifest
import android.app.Activity
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Build
import android.os.Environment
import android.provider.Settings
import android.text.TextUtils
import android.util.Log
import androidx.core.app.ActivityCompat
import androidx.core.content.ContextCompat
import java.io.File
import java.io.FileWriter
import java.io.IOException
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

object LogFileHelper {
    private const val TAG = "MicroLogX"

    private const val DIR = "blackbox"
    const val REQUEST_CODE_WRITE_EXTERNAL = 1001

    fun ensureDir(context: Context): File? {
        if (!hasStoragePermission(context)) {
            Log.e(TAG, "permission not granted , now request it")
            requestStoragePermission(context)
            return null
        }

        val sd = Environment.getExternalStorageDirectory()
        val dir = File(sd, DIR)
        if (!dir.exists()) {
            if (!dir.mkdirs()) {
                Log.e(TAG, "Failed to create directory: ${dir.absolutePath}")
                return null
            }
        }
        return dir
    }

    fun formatFileName(appName: String?, pid: Int): String {
        val name = if (TextUtils.isEmpty(appName)) "unknown" else appName!!.replace('/', '_')
        return "$name-$pid.log"
    }

    fun writeLog(context: Context, appName: String?, pid: Int, message: String) {
        val dir = ensureDir(context) ?: run {
            Log.e(TAG, "Cannot write log: directory is null")
            return
        }
        
        val fileName = formatFileName(appName, pid)
        val file = File(dir, fileName)
        
        try {
            val fw = FileWriter(file, true)
            val sdf = SimpleDateFormat("yyyy-MM-dd HH:mm:ss.SSS", Locale.getDefault())
            fw.append(sdf.format(Date()))
            fw.append(" ")
            fw.append(message)
            fw.append("\n")
            fw.flush()
            fw.close()
            try {
            } catch (e: Exception) {
                // ignore logging errors
            }
        } catch (e: IOException) {
            Log.e(TAG, "Failed to write log to file: ${file.absolutePath}", e)
        } catch (e: Exception) {
            Log.e(TAG, "Unexpected error while writing log", e)
        }
    }

    private fun hasStoragePermission(context: Context): Boolean {
        return if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            try {
                Environment.isExternalStorageManager()
            } catch (e: Exception) {
                Log.e(TAG, "Failed to check external storage manager permission", e)
                false
            }
        } else {
            ContextCompat.checkSelfPermission(context, Manifest.permission.WRITE_EXTERNAL_STORAGE) == android.content.pm.PackageManager.PERMISSION_GRANTED
        }
    }

    private fun requestStoragePermission(context: Context) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            try {
                val intent = Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION)
                intent.data = Uri.parse("package:" + context.packageName)
                if (context is Activity) {
                    context.startActivity(intent)
                } else {
                    intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                    context.startActivity(intent)
                }
            } catch (e: Exception) {
                Log.e(TAG, "Failed to start manage all files access permission", e)
                try {
                    val intent = Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION)
                    intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                    context.startActivity(intent)
                } catch (e2: Exception) {
                    Log.e(TAG, "Failed to start fallback file access permission", e2)
                }
            }
        } else {
            if (context is Activity) {
                ActivityCompat.requestPermissions(
                    context,
                    arrayOf(Manifest.permission.WRITE_EXTERNAL_STORAGE),
                    REQUEST_CODE_WRITE_EXTERNAL
                )
            } else {
                Log.e(TAG, "Cannot request storage permission: context is not Activity")
            }
        }
    }
}