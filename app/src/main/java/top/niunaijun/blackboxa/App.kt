package top.niunaijun.blackboxa

import android.app.Application
import android.content.Context
import android.util.Log
import top.niunaijun.blackbox.BlackBoxCore
import top.niunaijun.blackbox.utils.compat.BuildCompat
import top.niunaijun.blackboxa.view.main.BlackBoxLoadCallback

/**
 * @Description:
 * @Author: wukaicheng
 * @CreateDate: 2021/4/29 21:21
 */


// - 应用的全局入口点
// - 生命周期比 Activity 长
// - 不能显示 UI
class App : Application() {

    companion object {
        private lateinit var context: Context

        fun getInstance(): Context {
            return context
        }

        const val TAG = "BApplication"
    }

    override fun attachBaseContext(base: Context?) {
        super.attachBaseContext(base)
        context = base!!
        val pid = android.os.Process.myPid();
        Log.d("MicroLX","[CoreApp] 当前进程PID: " + pid);

        try {

            val callback = BlackBoxLoadCallback()
            callback.attachBaseContext(context)
            callback.addLifecycleCallback()

        } catch (e: Exception) {
            e.printStackTrace()
        }
        Log.d("MicroLX","[CoreApp] 当前进程PIDX2: " + pid);
    }

    override fun onCreate() {
        super.onCreate()
//        UMConfigure.init(this,,BuildConfig.FLAVOR,0,String pushSecret);
        BlackBoxCore.get().doCreate()
    }
}