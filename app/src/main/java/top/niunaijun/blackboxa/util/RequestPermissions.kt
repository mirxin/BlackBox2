package top.niunaijun.blackboxa.util

import android.Manifest
import android.app.Activity
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Build
import android.provider.Settings
import androidx.activity.result.ActivityResultLauncher
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AlertDialog
import androidx.core.content.ContextCompat
import androidx.fragment.app.FragmentActivity

/**
 * 权限请求Utils
 */
object RequestPermissions {
    private val defaultPermissions = arrayOf(
        Manifest.permission.WRITE_EXTERNAL_STORAGE,
        Manifest.permission.READ_EXTERNAL_STORAGE
    )

    /**
     * 一键请求默认权限（读写外部存储）。
     * 推荐在 Activity 启动时或用户触发时调用。
     * 使用示例：在 Activity 的 onCreate 中调用 RequestPermissions.requestIfNeeded(this)
     */
    fun requestIfNeeded(activity: FragmentActivity, onComplete: ((granted: Boolean) -> Unit)? = null) {
        requestIfNeeded(activity, defaultPermissions, false, onComplete)
    }

    /**
     * 提供一个重载，允许直接传入 requireAllGranted（便于命名参数调用）。
     */
    fun requestIfNeeded(activity: FragmentActivity, requireAllGranted: Boolean, onComplete: ((granted: Boolean) -> Unit)? = null) {
        requestIfNeeded(activity, defaultPermissions, requireAllGranted, onComplete)
    }

    fun requestIfNeeded(
        activity: FragmentActivity,
        permissions: Array<String>,
        requireAllGranted: Boolean = false,
        onComplete: ((granted: Boolean) -> Unit)? = null
    ) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            // 检查是否有 MANAGE_EXTERNAL_STORAGE
            try {
                if (android.os.Environment.isExternalStorageManager()) {
                    onComplete?.invoke(true)
                    return
                }
            } catch (_: Exception) {
            }
            // 引导用户到设定页面授予“所有文件访问权限”。如果这是必须权限且用户拒绝，退出应用。
            val builder = AlertDialog.Builder(activity)
                .setTitle("需要存储权限")
                .setMessage("为了写入日志，需要允许“所有文件访问”。请授权，否则应用将退出。")
                .setPositiveButton("去设置") { _, _ ->
                    try {
                        val intent = Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION)
                        intent.data = Uri.parse("package:${activity.packageName}")
                        activity.startActivity(intent)
                    } catch (e: Exception) {
                        val intent = Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION)
                        intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                        activity.startActivity(intent)
                    }
                }

            if (requireAllGranted) {
                builder.setNegativeButton("退出") { _, _ ->
                    try {
                        activity.finishAffinity()
                    } catch (_: Exception) {
                    }
                    System.exit(0)
                }
            } else {
                builder.setNegativeButton("取消") { dialog, _ -> dialog.dismiss() }
            }

            builder.show()

            onComplete?.invoke(false)
            return
        }

        // 对于低版本，使用 Activity Result API 请求权限
        val needed = permissions.filter {
            ContextCompat.checkSelfPermission(activity, it) != android.content.pm.PackageManager.PERMISSION_GRANTED
        }.toTypedArray()

        if (needed.isEmpty()) {
            onComplete?.invoke(true)
            return
        }
        val launcherKey = "request_permissions_${System.currentTimeMillis()}"
        val launcher: ActivityResultLauncher<Array<String>> = activity.activityResultRegistry
            .register(launcherKey, ActivityResultContracts.RequestMultiplePermissions()) { results ->
                // results 是 Map<String, Boolean>
                val allGranted = results.values.all { it }
                if (!allGranted && requireAllGranted) {
                    try {
                        activity.finishAffinity()
                    } catch (_: Exception) {
                    }
                    System.exit(0)
                }
                onComplete?.invoke(allGranted)
            }

        launcher.launch(needed)
    }

}
