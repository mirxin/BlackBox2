package xin.micro.blackboxa.view.apps

import android.view.View
import android.view.ViewGroup
import xin.micro.blackboxa.bean.AppInfo
import xin.micro.blackboxa.databinding.ItemAppBinding
import xin.micro.blackboxa.util.inflateBinding
import xin.micro.blackboxa.view.base.BaseAdapter

/**
 *
 * @Description: 软件显示界面适配器
 * @Author: wukaicheng
 * @CreateDate: 2021/4/29 21:52
 */

class AppsAdapter : BaseAdapter<ItemAppBinding, AppInfo>() {
    override fun getViewBinding(parent: ViewGroup): ItemAppBinding {
        return inflateBinding(getLayoutInflater(parent))

    }

    override fun initView(binding: ItemAppBinding, position: Int, data: AppInfo) {
        binding.icon.setImageDrawable(data.icon)
        binding.name.text = data.name
            binding.cornerLabel.visibility = View.INVISIBLE
    }
}