package xin.micro.blackboxa.view.setting;

import android.os.Bundle;

import xin.micro.blackboxa.R;
import xin.micro.blackboxa.databinding.ActivitySettingBinding;
import xin.micro.blackboxa.util.ViewBindingEx;
import xin.micro.blackboxa.view.base.BaseActivity;

public class SettingActivity extends BaseActivity {
    private ActivitySettingBinding viewBinding;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        viewBinding = ActivitySettingBinding.inflate(getLayoutInflater());
        setContentView(viewBinding.getRoot());
        initToolbar(viewBinding.toolbarLayout.toolbar, R.string.setting, true, null);
        getSupportFragmentManager().beginTransaction()
                .replace(R.id.fragment, new SettingFragment())
                .commit();
    }
}
