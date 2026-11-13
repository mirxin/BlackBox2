package xin.micro.blackboxa.view.plugins;

import android.os.Bundle;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import androidx.activity.result.ActivityResultLauncher;
import androidx.activity.result.contract.ActivityResultContracts;
import androidx.appcompat.app.AlertDialog;
import androidx.appcompat.widget.Toolbar;
import androidx.recyclerview.widget.LinearLayoutManager;
import androidx.recyclerview.widget.RecyclerView;

import java.io.IOException;
import java.util.ArrayList;
import java.util.List;

import xin.micro.blackbox.share.plugins.PluginDescriptor;
import xin.micro.blackbox.share.plugins.PluginManager;
import xin.micro.blackboxa.R;
import xin.micro.blackboxa.view.base.BaseActivity;

/**
 * 插件管理页。
 *
 * <p>列表每行右侧是滑动开关，控制插件是否启用：关闭开关即把插件文件名从
 * {@code <id>.zip} 改成 {@code <id>.zip.disable}，开启则改回来。
 * 被禁用的插件不会同步到虚拟应用的 cache 目录，因此下次启动虚拟应用时不会被加载。</p>
 *
 * <p>有界面的插件（在主进程里调过 {@code PluginApi.registerUi}）在行内多一个「进入」
 * 按钮，点开由 {@link PluginUiActivity} 承载；点击整行等价于点这个按钮。</p>
 */
public class PluginManagerActivity extends BaseActivity {
    private final List<PluginDescriptor> plugins = new ArrayList<>();
    private PluginAdapter adapter;
    private TextView emptyView;

    private final ActivityResultLauncher<String> pluginPicker = registerForActivityResult(
            new ActivityResultContracts.GetContent(), uri -> {
                if (uri == null) {
                    return;
                }
                try {
                    PluginDescriptor plugin = PluginManager.importPlugin(this, uri);
                    refreshPlugins();
                    Toast.makeText(this, getString(R.string.plugin_imported, plugin.name), Toast.LENGTH_LONG).show();
                } catch (IOException | RuntimeException e) {
                    Toast.makeText(this, getString(R.string.plugin_import_failed, e.getMessage()), Toast.LENGTH_LONG)
                            .show();
                }
            });

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        Toolbar toolbar = new Toolbar(this);
        TypedValue actionBarSize = new TypedValue();
        getTheme().resolveAttribute(android.R.attr.actionBarSize, actionBarSize, true);
        int toolbarHeight = TypedValue.complexToDimensionPixelSize(
                actionBarSize.data, getResources().getDisplayMetrics());
        root.addView(toolbar, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, toolbarHeight));
        initToolbar(toolbar, R.string.plugin_manager, true, null);

        Button addButton = new Button(this);
        addButton.setText(R.string.plugin_add);
        addButton.setOnClickListener(view -> pluginPicker.launch("*/*"));
        root.addView(addButton, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));

        emptyView = new TextView(this);
        emptyView.setText(R.string.plugin_empty);
        emptyView.setGravity(Gravity.CENTER);
        emptyView.setVisibility(View.GONE);
        root.addView(emptyView, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));

        RecyclerView recyclerView = new RecyclerView(this);
        recyclerView.setLayoutManager(new LinearLayoutManager(this));
        adapter = new PluginAdapter();
        adapter.setOnItemClick((position, binding, plugin) -> openPluginUi(plugin));
        adapter.setOnItemLongClick((position, binding, plugin) -> showRemoveDialog(plugin));
        adapter.setOnToggleListener(this::togglePlugin);
        adapter.setOnOpenUiListener(this::openPluginUi);
        recyclerView.setAdapter(adapter);
        root.addView(recyclerView, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, 0, 1));

        setContentView(root);
        refreshPlugins();
    }

    private void refreshPlugins() {
        plugins.clear();
        plugins.addAll(PluginManager.getInstalledPlugins(this));
        adapter.replaceData(plugins);
        emptyView.setVisibility(plugins.isEmpty() ? View.VISIBLE : View.GONE);
    }

    /**
     * 滑动开关回调。
     *
     * <p>失败时把开关状态拨回去：{@link PluginAdapter} 里 {@code setChecked} 会再次进入
     * 这个回调，但 {@code isChecked} 与新描述符的 {@code enabled} 相同，会被拦下，不会递归。</p>
     */
    private void togglePlugin(int position, PluginDescriptor plugin, boolean enabled) {
        try {
            boolean nowEnabled = PluginManager.setPluginEnabled(this, plugin.id, enabled);
            refreshPlugins();
            Toast.makeText(this,
                    nowEnabled
                            ? getString(R.string.plugin_enabled_toast, plugin.name)
                            : getString(R.string.plugin_disabled_toast, plugin.name, plugin.id),
                    Toast.LENGTH_LONG).show();
        } catch (IOException | RuntimeException e) {
            refreshPlugins();
            Toast.makeText(this, getString(R.string.plugin_toggle_failed, e.getMessage()),
                    Toast.LENGTH_LONG).show();
        }
    }

    /** 打开插件注册的界面；没注册就提示（而不是点进去白屏）。 */
    private void openPluginUi(PluginDescriptor plugin) {
        if (PluginManager.getUiPage(plugin.id) == null) {
            Toast.makeText(this, getString(R.string.plugin_no_ui, plugin.name), Toast.LENGTH_SHORT).show();
            return;
        }
        startActivity(PluginUiActivity.createIntent(this, plugin.id));
    }

    private void showRemoveDialog(PluginDescriptor plugin) {
        new AlertDialog.Builder(this)
                .setTitle(R.string.plugin_remove_title)
                .setMessage(getString(R.string.plugin_remove_message, plugin.name))
                .setNegativeButton(android.R.string.cancel, null)
                .setPositiveButton(android.R.string.ok, (dialog, which) -> removePlugin(plugin))
                .show();
    }

    private void removePlugin(PluginDescriptor plugin) {
        try {
            PluginManager.removePlugin(this, plugin.id);
            refreshPlugins();
            Toast.makeText(this, R.string.plugin_deleted, Toast.LENGTH_LONG).show();
        } catch (IOException e) {
            Toast.makeText(this, getString(R.string.plugin_import_failed, e.getMessage()), Toast.LENGTH_LONG).show();
        }
    }
}
