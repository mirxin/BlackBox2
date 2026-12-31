package xin.micro.blackboxa.view.main;

import android.content.Intent;
import android.os.Bundle;

import androidx.appcompat.app.AlertDialog;
import androidx.appcompat.app.AppCompatActivity;
import androidx.lifecycle.ViewModelProvider;

import java.util.List;

import xin.micro.blackbox.share.plugins.PluginDescriptor;
import xin.micro.blackboxa.R;
import xin.micro.blackboxa.util.BundledPluginInstaller;
import xin.micro.blackboxa.util.InjectionUtil;
import xin.micro.blackboxa.view.list.ListViewModel;

public class WelcomeActivity extends AppCompatActivity {
    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        jump();
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        previewInstalledAppList();
        installBundledPluginsAndEnter();
    }

    /**
     * 首次启动自动安装 assets/plugins 下的插件。主进程入口的插件在本次进程里已经错过
     * 加载时机（加载点在 Application 初始化阶段），因此需要提示用户重启。
     */
    private void installBundledPluginsAndEnter() {
        List<PluginDescriptor> installed = BundledPluginInstaller.installOnFirstLaunch(this);
        StringBuilder mainPluginNames = new StringBuilder();
        for (PluginDescriptor plugin : installed) {
            if (plugin.mainEntryClass == null) {
                continue;
            }
            if (mainPluginNames.length() > 0) {
                mainPluginNames.append('\n');
            }
            mainPluginNames.append(plugin.name);
        }
        if (mainPluginNames.length() == 0) {
            jump();
            return;
        }
        new AlertDialog.Builder(this)
                .setTitle(R.string.plugin_restart_title)
                .setMessage(getString(R.string.plugin_restart_message, mainPluginNames.toString()))
                .setCancelable(false)
                .setPositiveButton(R.string.plugin_restart_confirm, (dialog, which) -> jump())
                .show();
    }

    private void jump() {
        Intent intent = new Intent(this, MainActivity.class);
        startActivity(intent);
        finish();
    }

    private void previewInstalledAppList() {
        ListViewModel viewModel = new ViewModelProvider(this, InjectionUtil.getListFactory())
                .get(ListViewModel.class);
        viewModel.previewInstalledList();
    }
}
