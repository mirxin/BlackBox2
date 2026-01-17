package top.niunaijun.blackboxa.util

import android.app.ProgressDialog
import android.content.Context
import android.view.KeyEvent

/**
 *
 * @Description:
 * @Author: wukaicheng
 * @CreateDate: 2021/4/30 23:04
 */
object LoadingUtil {

    fun createLoadingDialog(context: Context): ProgressDialog {
        return ProgressDialog(context).apply {
            setMessage("加载中...")
            setCancelable(false)
            setOnKeyListener { _, keyCode, _ ->
                if (keyCode == KeyEvent.KEYCODE_BACK || keyCode == KeyEvent.KEYCODE_ESCAPE) {
                    return@setOnKeyListener true
                }
                false
            }
        }
    }

    fun showLoading(dialog: ProgressDialog) {
        if (!dialog.isShowing) {
            dialog.show()
        }
    }

    fun hideLoading(dialog: ProgressDialog?) {
        dialog?.let {
            if (it.isShowing) {
                it.dismiss()
            }
        }
    }
}