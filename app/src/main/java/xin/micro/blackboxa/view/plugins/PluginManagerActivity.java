package xin.micro.blackboxa.view.plugins;

import android.os.Bundle;
import android.view.Gravity;
import android.view.View;
import android.util.TypedValue;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ListView;
import android.widget.TextView;
import android.widget.Toast;

import androidx.activity.result.ActivityResultLauncher;
import androidx.activity.result.contract.ActivityResultContracts;
import androidx.appcompat.app.AlertDialog;
import androidx.appcompat.widget.Toolbar;

import java.io.IOException;
import java.util.ArrayList;
import java.util.List;

import xin.micro.blackbox.client.plugins.PluginDescriptor;
import xin.micro.blackbox.client.plugins.PluginManager;
import xin.micro.blackboxa.R;
import xin.micro.blackboxa.view.base.BaseActivity;

public class PluginManagerActivity extends BaseActivity {
    private final List<PluginDescriptor> plugins = new ArrayList<>();
    private ArrayAdapter<String> adapter;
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

        ListView listView = new ListView(this);
        emptyView = new TextView(this);
        emptyView.setText(R.string.plugin_empty);
        emptyView.setGravity(Gravity.CENTER);
        emptyView.setVisibility(View.GONE);
        root.addView(emptyView, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
        root.addView(listView, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, 0, 1));
        adapter = new ArrayAdapter<>(this, android.R.layout.simple_list_item_1,
                android.R.id.text1, new ArrayList<>());
        listView.setAdapter(adapter);
        listView.setOnItemLongClickListener((parent, view, position, id) -> {
            PluginDescriptor plugin = plugins.get(position);
            new AlertDialog.Builder(this)
                    .setTitle(R.string.plugin_remove_title)
                    .setMessage(getString(R.string.plugin_remove_message, plugin.name))
                    .setNegativeButton(android.R.string.cancel, null)
                    .setPositiveButton(android.R.string.ok, (dialog, which) -> removePlugin(plugin))
                    .show();
            return true;
        });

        setContentView(root);
        refreshPlugins();
    }

    private void refreshPlugins() {
        plugins.clear();
        plugins.addAll(PluginManager.getInstalledPlugins(this));
        List<String> rows = new ArrayList<>();
        for (PluginDescriptor plugin : plugins) {
            rows.add(plugin.name + "  " + plugin.id + "\n"
                    + plugin.description + "  v" + plugin.versionCode);
        }
        adapter.clear();
        adapter.addAll(rows);
        emptyView.setVisibility(plugins.isEmpty() ? View.VISIBLE : View.GONE);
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