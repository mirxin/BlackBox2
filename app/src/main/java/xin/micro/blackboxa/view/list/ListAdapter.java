package xin.micro.blackboxa.view.list;

import android.view.ViewGroup;

import android.view.LayoutInflater;

import xin.micro.blackboxa.bean.AppInfo;
import xin.micro.blackboxa.databinding.ItemPackageBinding;
import xin.micro.blackboxa.view.base.BaseAdapter;

public class ListAdapter extends BaseAdapter<ItemPackageBinding, AppInfo> {
    @Override
    public ItemPackageBinding getViewBinding(ViewGroup parent) {
        return ItemPackageBinding.inflate(LayoutInflater.from(parent.getContext()), parent, false);
    }

    @Override
    public void initView(ItemPackageBinding binding, int position, AppInfo data) {
        binding.icon.setImageDrawable(data.getIcon());
        binding.name.setText(data.getName());
        binding.packageName.setText(data.getPackageName());
    }
}
