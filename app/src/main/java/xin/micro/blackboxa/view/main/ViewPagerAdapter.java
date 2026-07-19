package xin.micro.blackboxa.view.main;

import androidx.annotation.NonNull;
import androidx.appcompat.app.AppCompatActivity;
import androidx.fragment.app.Fragment;
import androidx.viewpager2.adapter.FragmentStateAdapter;

import java.util.ArrayList;
import java.util.List;

import xin.micro.blackboxa.view.apps.AppsFragment;

public class ViewPagerAdapter extends FragmentStateAdapter {
    private List<AppsFragment> fragmentList = new ArrayList<>();

    public ViewPagerAdapter(AppCompatActivity appCompatActivity) {
        super(appCompatActivity);
    }

    public void replaceData(List<AppsFragment> list) {
        this.fragmentList = list;
        notifyDataSetChanged();
    }

    @Override
    public int getItemCount() {
        return fragmentList.size();
    }

    @NonNull
    @Override
    public Fragment createFragment(int position) {
        return fragmentList.get(position);
    }
}
