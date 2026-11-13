package xin.micro.blackboxa.view.plugins;

import android.content.Context;
import android.content.Intent;
import android.os.Bundle;
import android.util.TypedValue;
import android.widget.LinearLayout;
import android.widget.Toast;

import androidx.activity.result.ActivityResultLauncher;
import androidx.activity.result.contract.ActivityResultContracts;
import androidx.annotation.Nullable;
import androidx.appcompat.widget.Toolbar;

import xin.micro.blackbox.share.plugins.PluginHost;
import xin.micro.blackbox.share.plugins.PluginManager;
import xin.micro.blackbox.share.plugins.PluginUiPage;
import xin.micro.blackboxa.view.base.BaseActivity;

/**
 * 插件界面的通用宿主 Activity。
 *
 * <p>插件 zip 里没有资源、也没有 Activity 清单项，所以插件 UI 只能是「一段代码」：
 * 插件在主进程 {@code onLoad} 里通过 {@code PluginApi.registerUi(PluginUiPage)} 注册，
 * 宿主用本类按插件 id 打开它。打开失败（插件没注册 / 已卸载）直接 finish，不留白页。</p>
 *
 * <p>本类同时是 {@link PluginHost} 的实现：插件页面通过它选文件 / 弹 Toast。</p>
 */
public class PluginUiActivity extends BaseActivity implements PluginHost {

    /** 插件 id，必须与 {@code boxplugin.json} 的 id 一致。 */
    public static final String EXTRA_PLUGIN_ID = "xin.micro.blackboxa.extra.PLUGIN_ID";

    private PluginUiPage page;
    private FilePickCallback pendingPickCallback;

    /** 用 launcher 而不是 startActivityForResult：宿主侧不依赖已废弃的回调链路。 */
    private final ActivityResultLauncher<String> filePicker = registerForActivityResult(
            new ActivityResultContracts.GetContent(), uri -> {
                FilePickCallback callback = pendingPickCallback;
                pendingPickCallback = null;
                if (callback != null) {
                    callback.onPicked(uri);
                }
            });

    public static Intent createIntent(Context context, String pluginId) {
        Intent intent = new Intent(context, PluginUiActivity.class);
        intent.putExtra(EXTRA_PLUGIN_ID, pluginId);
        return intent;
    }

    @Override
    protected void onCreate(@Nullable Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        String pluginId = getIntent() == null ? null : getIntent().getStringExtra(EXTRA_PLUGIN_ID);
        page = PluginManager.getUiPage(pluginId);
        if (page == null) {
            // 插件没注册界面（或加载失败）：直接退出，不要留一个空白页
            Toast.makeText(this, getString(xin.micro.blackboxa.R.string.plugin_no_ui, pluginId),
                    Toast.LENGTH_LONG).show();
            finish();
            return;
        }
        page.onAttachHost(this);

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);

        Toolbar toolbar = new Toolbar(this);
        TypedValue actionBarSize = new TypedValue();
        getTheme().resolveAttribute(android.R.attr.actionBarSize, actionBarSize, true);
        int toolbarHeight = TypedValue.complexToDimensionPixelSize(
                actionBarSize.data, getResources().getDisplayMetrics());
        root.addView(toolbar, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, toolbarHeight));

        setSupportActionBar(toolbar);
        if (getSupportActionBar() != null) {
            getSupportActionBar().setDisplayHomeAsUpEnabled(true);
            getSupportActionBar().setTitle(page.getTitle(this));
        }
        toolbar.setNavigationOnClickListener(v -> finish());

        root.addView(page.createView(this), new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, 0, 1));
        setContentView(root);
    }

    // ------------------------------------------------------------------
    // PluginHost
    // ------------------------------------------------------------------

    @Override
    public void pickFile(String mimeType, FilePickCallback callback) {
        FilePickCallback previous = pendingPickCallback;
        pendingPickCallback = callback;
        if (previous != null) {
            // 上一次还没回来就再来一次：让上一次拿到 null，避免回调永远悬着
            previous.onPicked(null);
        }
        filePicker.launch(mimeType == null ? "*/*" : mimeType);
    }

    @Override
    public void toast(CharSequence text) {
        Toast.makeText(this, text, Toast.LENGTH_LONG).show();
    }
}
