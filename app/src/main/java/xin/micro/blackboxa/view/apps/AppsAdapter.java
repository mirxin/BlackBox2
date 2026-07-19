package xin.micro.blackboxa.view.apps;

import android.view.LayoutInflater;
import android.view.View;
import android.view.ViewGroup;

import xin.micro.blackboxa.bean.AppInfo;
import xin.micro.blackboxa.databinding.ItemAppBinding;
import xin.micro.blackboxa.view.base.BaseAdapter;

public class AppsAdapter extends BaseAdapter<ItemAppBinding, AppInfo> {
    @Override
    public ItemAppBinding getViewBinding(ViewGroup parent) {
        return ItemAppBinding.inflate(LayoutInflater.from(parent.getContext()), parent, false);
    }

    @Override
    public void initView(ItemAppBinding binding, int position, AppInfo data) {
        binding.icon.setImageDrawable(data.getIcon());
        binding.name.setText(data.getName());
        binding.cornerLabel.setVisibility(View.INVISIBLE);
    }
}
