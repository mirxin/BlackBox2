package xin.micro.blackboxa.util

import android.content.Context
import android.view.KeyEvent
import com.afollestad.materialdialogs.MaterialDialog

/**
 *
 * @Description:
 * @Author: wukaicheng
 * @CreateDate: 2021/4/30 23:04
 */
object LoadingUtil {

    fun createLoadingDialog(context: Context): MaterialDialog {
        return MaterialDialog(context).apply {
            title(text = "加载中...")
            message(text = "请稍候")
            cancelable(false)
            cancelOnTouchOutside(false)
            setOnKeyListener { _, keyCode, _ ->
                if (keyCode == KeyEvent.KEYCODE_BACK || keyCode == KeyEvent.KEYCODE_ESCAPE) {
                    return@setOnKeyListener true
                }
                false
            }
        }
    }

    fun showLoading(dialog: MaterialDialog) {
        if (!dialog.isShowing) {
            dialog.show()
        }
    }

    fun hideLoading(dialog: MaterialDialog?) {
        dialog?.let {
            if (it.isShowing) {
                it.dismiss()
            }
        }
    }
}