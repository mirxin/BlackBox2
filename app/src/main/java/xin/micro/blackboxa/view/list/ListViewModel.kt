package xin.micro.blackboxa.view.list

import androidx.lifecycle.MutableLiveData
import xin.micro.blackboxa.bean.AppInfo
import xin.micro.blackboxa.data.AppsRepository
import xin.micro.blackboxa.view.base.BaseViewModel

/**
 *
 * @Description:
 * @Author: wukaicheng
 * @CreateDate: 2021/4/29 22:36
 */
class ListViewModel(private val repo: AppsRepository) : BaseViewModel() {

    val appsLiveData = MutableLiveData<List<AppInfo>>()

    val previewingLiveData = MutableLiveData<Boolean>()

    fun previewInstalledList() {
        launchOnUI{
            repo.previewInstallList(previewingLiveData, appsLiveData)
        }
    }

    fun getInstallAppList(){
        launchOnUI {
            repo.getInstalledAppList(previewingLiveData,appsLiveData)
        }
    }

}