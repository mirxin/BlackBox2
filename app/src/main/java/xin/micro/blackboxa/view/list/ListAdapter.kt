package xin.micro.blackboxa.view.list

import android.view.ViewGroup
import xin.micro.blackboxa.bean.AppInfo
import xin.micro.blackboxa.databinding.ItemPackageBinding
import xin.micro.blackboxa.util.newBindingViewHolder
import xin.micro.blackboxa.view.base.BaseAdapter

/**
 *
 * @Description: 软件显示界面适配器
 * @Author: wukaicheng
 * @CreateDate: 2021/4/29 21:52
 */

class ListAdapter : BaseAdapter<ItemPackageBinding, AppInfo>() {
    override fun getViewBinding(parent: ViewGroup): ItemPackageBinding {
        return newBindingViewHolder(parent, false)

    }

    override fun initView(binding: ItemPackageBinding, position: Int, data: AppInfo) {
        binding.icon.setImageDrawable(data.icon)
        binding.name.text = data.name
        binding.packageName.text = data.packageName
    }
}