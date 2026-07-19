package xin.micro.blackboxa.view.main

import android.app.Application
import android.content.Context
import android.util.Log
import xin.micro.blackboxa.util.VirtualAppLogger
import xin.micro.blackbox.BlackBoxCore
import xin.micro.blackboxa.App

/**
 *
 * @Description:
 * @Author: wukaicheng
 * @CreateDate: 2021/5/6 23:38
 */
class BlackBoxLoadCallback {

    fun attachBaseContext(context: Context){

        val sharedPreferences = context.getSharedPreferences(context.packageName+"_preferences",Context.MODE_PRIVATE)

        val isHideRoot = sharedPreferences.getBoolean("root_hide",false)

        BlackBoxCore.get().doAttachBaseContext(context)
    }


    //可以设定Event : 一切之前 onCreate前 onCreate后
    fun addLifecycleCallback(){

    }

}