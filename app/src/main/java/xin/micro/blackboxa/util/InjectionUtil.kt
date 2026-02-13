package xin.micro.blackboxa.util

import android.app.Application
import xin.micro.blackboxa.App
import xin.micro.blackboxa.data.AppsRepository
import xin.micro.blackboxa.view.apps.AppsFactory
import xin.micro.blackboxa.view.list.ListFactory

/**
 *
 * @Description:
 * @Author: wukaicheng
 * @CreateDate: 2021/4/29 22:38
 */
object InjectionUtil {

    private val appsRepository = AppsRepository()


    fun getAppsFactory() : AppsFactory {
        return AppsFactory(appsRepository)
    }

    fun getListFactory(): ListFactory {
        return ListFactory(appsRepository)
    }
}