package xin.micro.blackboxa.view.xposed;

import android.content.ContentResolver;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.provider.OpenableColumns;
import android.text.InputType;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.EditText;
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
import java.io.InputStream;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

import xin.micro.blackbox.xposed.manage.XposedModuleEntry;
import xin.micro.blackbox.xposed.manage.XposedModuleManager;
import xin.micro.blackboxa.R;
import xin.micro.blackboxa.view.base.BaseActivity;

/**
 * Xposed 模块管理页：列出 / 安装 / 启用停用 / 删除 / 改作用域。
 *
 * <p>所有持久化都交给 {@link XposedModuleManager}（box-xposed 模块），本类只做 UI：
 * 选择一个 APK → 让用户确认模块 ID → 交给管理器导入 → 刷新列表。</p>
 *
 * <p>布局是纯代码构建的 LinearLayout（Toolbar + 按钮行 + RecyclerView + 空态文本），
 * 与同目录的 {@code PluginManagerActivity} / {@code LinkProcessActivity} 一致；
 * 只有列表行用了 XML（{@code item_xposed_module.xml}）以便走 viewBinding。</p>
 */
public class XposedManagerActivity extends BaseActivity {

    /** 框架实现的 Xposed API 版本，与 box-xposed 的 XposedBridge.XPOSED_BRIDGE_VERSION 一致。 */
    private static final int FRAMEWORK_API_VERSION = 82;

    private final List<XposedModuleEntry> modules = new ArrayList<>();
    private XposedModuleAdapter adapter;
    private TextView emptyView;
    private EditText pendingIdEditor;
    /** 配置损坏的提示框是否正在显示：onResume 每次都刷新，不加这个会叠一串。 */
    private boolean configErrorDialogShowing;

    /**
     * 选 APK 用 {@code GetContent}：系统文件选择器能直接给到 {@code content://} 流，
     * 不需要申请存储权限，也不必先复制到中间目录。
     */
    private final ActivityResultLauncher<String> apkPicker = registerForActivityResult(
            new ActivityResultContracts.GetContent(), uri -> {
                if (uri == null) {
                    return;
                }
                askModuleId(uri);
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
        initToolbar(toolbar, R.string.xposed_manager, true, null);

        LinearLayout actionRow = new LinearLayout(this);
        actionRow.setOrientation(LinearLayout.HORIZONTAL);

        Button addButton = new Button(this);
        addButton.setText(R.string.xposed_add);
        addButton.setOnClickListener(view -> apkPicker.launch("application/vnd.android.package-archive"));
        actionRow.addView(addButton, new LinearLayout.LayoutParams(0,
                LinearLayout.LayoutParams.WRAP_CONTENT, 1));

        Button refreshButton = new Button(this);
        refreshButton.setText(R.string.xposed_refresh);
        refreshButton.setOnClickListener(view -> refreshModules());
        actionRow.addView(refreshButton, new LinearLayout.LayoutParams(0,
                LinearLayout.LayoutParams.WRAP_CONTENT, 1));

        root.addView(actionRow, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));

        emptyView = new TextView(this);
        emptyView.setText(R.string.xposed_empty);
        emptyView.setGravity(Gravity.CENTER);
        emptyView.setPadding(32, 32, 32, 32);
        emptyView.setVisibility(View.GONE);
        root.addView(emptyView, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));

        RecyclerView recyclerView = new RecyclerView(this);
        recyclerView.setLayoutManager(new LinearLayoutManager(this));
        adapter = new XposedModuleAdapter();
        adapter.setOnItemClick((position, binding, module) -> showModuleDetail(module));
        adapter.setOnItemLongClick((position, binding, module) -> showRemoveDialog(module));
        adapter.setOnToggleListener(this::toggleModule);
        recyclerView.setAdapter(adapter);
        root.addView(recyclerView, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, 0, 1));

        setContentView(root);
        // 不在 onCreate 里再调一次 refreshModules()：onResume 紧随其后必然执行，
        // 两次刷新在配置损坏时会叠两个提示框。
    }

    @Override
    protected void onResume() {
        super.onResume();
        // 用户可能在别的界面（比如文件管理器）改了配置，回来时重新读一次
        refreshModules();
    }

    /**
     * 读配置并刷新列表。
     *
     * <p>配置文件存在但不是合法 JSON 时抛 {@link IOException}：此时<b>不能</b>静默显示空列表
     * —— 用户会以为模块都丢了，然后重新导入，反而把原来的配置覆盖掉。这里改成弹一个
     * 明确提示，列表保持上一次的结果。</p>
     */
    private void refreshModules() {
        try {
            // 传 Context 才会去读 APK 的 xposedminversion（管理界面要显示 API 版本）
            List<XposedModuleEntry> loaded = XposedModuleManager.getModules(this);
            modules.clear();
            modules.addAll(loaded);
            adapter.replaceData(modules);
            emptyView.setVisibility(modules.isEmpty() ? View.VISIBLE : View.GONE);
        } catch (IOException e) {
            emptyView.setVisibility(modules.isEmpty() ? View.VISIBLE : View.GONE);
            if (configErrorDialogShowing || isFinishing()) {
                return;
            }
            configErrorDialogShowing = true;
            new AlertDialog.Builder(this)
                    .setTitle(R.string.xposed_manager)
                    .setMessage(getString(R.string.xposed_config_error, e.getMessage())
                            + "\n\n" + getString(R.string.xposed_config_error_action))
                    .setPositiveButton(android.R.string.ok, null)
                    .setOnDismissListener(dialog -> configErrorDialogShowing = false)
                    .show();
        }
    }

    // ---------------------------------------------------------------------
    // 安装
    // ---------------------------------------------------------------------

    /**
     * 让用户确认模块 ID。
     *
     * <p>默认取文件名（去扩展名、规整成合法 ID）；用户也可以改成别的。ID 同时决定
     * APK 的落地文件名，因此同名导入是「覆盖升级」。</p>
     */
    private void askModuleId(Uri uri) {
        String fileName = getDisplayName(uri);
        String suggested = XposedModuleManager.deriveId(fileName);
        if (suggested == null) {
            suggested = "module";
        }

        pendingIdEditor = new EditText(this);
        pendingIdEditor.setInputType(InputType.TYPE_CLASS_TEXT);
        pendingIdEditor.setText(suggested);
        pendingIdEditor.setSelection(pendingIdEditor.getText().length());
        int padding = (int) (getResources().getDisplayMetrics().density * 24);
        pendingIdEditor.setPadding(padding, 0, padding, 0);

        new AlertDialog.Builder(this)
                .setTitle(R.string.xposed_id_title)
                .setMessage(getString(R.string.xposed_id_message, fileName == null ? "所选文件" : fileName))
                .setView(pendingIdEditor)
                .setNegativeButton(android.R.string.cancel, null)
                .setPositiveButton(android.R.string.ok,
                        (dialog, which) -> importModule(uri, pendingIdEditor.getText().toString()))
                .show();
    }

    private void importModule(Uri uri, String rawId) {
        String id = rawId == null ? "" : rawId.trim();
        ContentResolver resolver = getContentResolver();
        try {
            if (id.isEmpty()) {
                throw new IOException("模块 ID 不能为空");
            }
            InputStream input = resolver.openInputStream(uri);
            XposedModuleEntry entry = XposedModuleManager.importModule(id, input);
            refreshModules();
            Toast.makeText(this, getString(R.string.xposed_installed, entry.getId()),
                    Toast.LENGTH_LONG).show();
        } catch (IOException | RuntimeException e) {
            Toast.makeText(this, getString(R.string.xposed_install_failed, messageOf(e)),
                    Toast.LENGTH_LONG).show();
        }
    }

    private String getDisplayName(Uri uri) {
        try (Cursor cursor = getContentResolver().query(uri,
                new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (cursor != null && cursor.moveToFirst()) {
                int index = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                if (index >= 0) {
                    String name = cursor.getString(index);
                    if (name != null && !name.isEmpty()) {
                        return name;
                    }
                }
            }
        } catch (Exception ignored) {
            // 某些 provider 不支持 query，退化成用最后一段路径
        }
        String lastPathSegment = uri.getLastPathSegment();
        return lastPathSegment == null ? null : lastPathSegment;
    }

    // ---------------------------------------------------------------------
    // 启用 / 停用
    // ---------------------------------------------------------------------

    /**
     * 开关回调：写 {@code modules[].enabled}，然后重新读配置刷新界面。
     *
     * <p>失败时同样刷新 —— {@link XposedModuleAdapter} 里 {@code setChecked} 会再次进入这个
     * 回调，但新描述符的 {@code enabled} 与开关状态一致，会被拦下，不会递归。</p>
     */
    private void toggleModule(int position, XposedModuleEntry module, boolean enabled) {
        try {
            boolean nowEnabled = XposedModuleManager.setModuleEnabled(module.getId(), enabled);
            refreshModules();
            Toast.makeText(this, nowEnabled
                            ? getString(R.string.xposed_enabled_toast, module.getId())
                            : getString(R.string.xposed_disabled_toast, module.getId()),
                    Toast.LENGTH_LONG).show();
        } catch (IOException | RuntimeException e) {
            refreshModules();
            Toast.makeText(this, getString(R.string.xposed_toggle_failed, messageOf(e)),
                    Toast.LENGTH_LONG).show();
        }
    }

    // ---------------------------------------------------------------------
    // 删除
    // ---------------------------------------------------------------------

    private void showRemoveDialog(XposedModuleEntry module) {
        new AlertDialog.Builder(this)
                .setTitle(R.string.xposed_remove_title)
                .setMessage(getString(R.string.xposed_remove_message, module.getId()))
                .setNegativeButton(android.R.string.cancel, null)
                .setPositiveButton(android.R.string.ok, (dialog, which) -> removeModule(module))
                .show();
    }

    private void removeModule(XposedModuleEntry module) {
        try {
            XposedModuleManager.removeModule(module.getId());
            refreshModules();
            Toast.makeText(this, getString(R.string.xposed_removed, module.getId()),
                    Toast.LENGTH_LONG).show();
        } catch (IOException | RuntimeException e) {
            Toast.makeText(this, getString(R.string.xposed_remove_failed, messageOf(e)),
                    Toast.LENGTH_LONG).show();
        }
    }

    // ---------------------------------------------------------------------
    // 作用域
    // ---------------------------------------------------------------------

    /**
     * 模块详情 / 诊断。
     *
     * <p>把「为什么加载不了」需要的全部信息集中到一处，并且可以一键复制发给开发者：</p>
     * <ul>
     *   <li>模块 API 版本（manifest 的 {@code xposedminversion}）与框架实现的 82 对比；</li>
     *   <li>入口数量、native 库、classes.dex 是否存在；</li>
     *   <li>APK 的绝对路径、大小、启用状态、作用域；</li>
     *   <li>状态为无效时，具体原因。</li>
     * </ul>
     */
    private void showModuleDetail(XposedModuleEntry module) {
        StringBuilder text = new StringBuilder();
        text.append("ID：").append(module.getId()).append('\n');
        text.append(getString(R.string.xposed_detail_api,
                module.getApiVersionText() == null
                        ? getString(R.string.xposed_api_undeclared)
                        : module.getApiVersionText())).append('\n');
        text.append("框架实现：API ").append(FRAMEWORK_API_VERSION).append('\n');
        text.append("状态：").append(module.isEnabled()
                ? getString(R.string.xposed_state_enabled)
                : getString(R.string.xposed_state_disabled)).append('\n');
        text.append(getString(R.string.xposed_scope, module.getScopeText())).append('\n');
        text.append("APK：").append(module.getApkName());
        if (module.getApkFile() != null && module.getApkFile().isFile()) {
            text.append("（").append(module.getApkFile().length()).append(" bytes）");
        }
        text.append('\n');
        text.append("诊断：").append(module.getDiagnostic() == null ? "-" : module.getDiagnostic())
                .append('\n');
        if (module.getDetail() != null && !module.getDetail().isEmpty()) {
            text.append("问题：").append(module.getDetail()).append('\n');
        }
        text.append('\n').append(getString(R.string.xposed_log_hint));

        final String content = text.toString();
        new AlertDialog.Builder(this)
                .setTitle(module.getId())
                .setMessage(content)
                .setNegativeButton(android.R.string.cancel, null)
                .setNeutralButton(R.string.xposed_scope_title,
                        (dialog, which) -> showScopeDialog(module))
                .setPositiveButton(android.R.string.copy, (dialog, which) -> copyToClipboard(content))
                .show();
    }

    private void copyToClipboard(String text) {
        try {
            android.content.ClipboardManager clipboard =
                    (android.content.ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
            if (clipboard != null) {
                clipboard.setPrimaryClip(
                        android.content.ClipData.newPlainText("xposed", text));
                Toast.makeText(this, R.string.xposed_diag_copied, Toast.LENGTH_SHORT).show();
            }
        } catch (Throwable ignored) {
            // 复制失败不影响看内容
        }
    }

    /**
     * 改作用域。输入框里一行一个访客包名；留空 = 全部应用。
     *
     * <p>这里只暴露包名维度：进程维度（{@code processes}）需要精确知道访客起了哪些进程，
     * 在手机上用一行一行手敲不现实，留给手工编辑 config.json。保存时<b>不动</b>已有的
     * {@code processes} 列表。</p>
     */
    private void showScopeDialog(XposedModuleEntry module) {
        EditText editor = new EditText(this);
        editor.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE);
        editor.setMinLines(3);
        editor.setGravity(Gravity.TOP | Gravity.START);
        editor.setText(joinPackages(module));
        int padding = (int) (getResources().getDisplayMetrics().density * 24);
        editor.setPadding(padding, 0, padding, 0);

        new AlertDialog.Builder(this)
                .setTitle(R.string.xposed_scope_title)
                .setMessage(R.string.xposed_scope_message)
                .setView(editor)
                .setNegativeButton(android.R.string.cancel, null)
                .setPositiveButton(android.R.string.ok,
                        (dialog, which) -> applyScope(module, editor.getText().toString()))
                .show();
    }

    /** 取出该模块当前的 packages 列表，一行一个填进输入框。 */
    private String joinPackages(XposedModuleEntry module) {
        StringBuilder builder = new StringBuilder();
        // 直接从管理器暴露的 scope 文本里拿不到原始列表，这里重新读一次配置
        try {
            for (String packageName : XposedModuleManager.getScopePackages(module.getId())) {
                if (builder.length() > 0) {
                    builder.append('\n');
                }
                builder.append(packageName);
            }
        } catch (IOException | RuntimeException ignored) {
            // 读不到就给空白，用户重新填
        }
        return builder.toString();
    }

    private void applyScope(XposedModuleEntry module, String rawText) {
        List<String> packages = new ArrayList<>();
        if (rawText != null) {
            packages.addAll(Arrays.asList(rawText.split("\\r?\\n")));
        }
        try {
            // 保留已有的 processes（UI 不编辑这一维）
            List<String> processes = XposedModuleManager.getScopeProcesses(module.getId());
            XposedModuleManager.setModuleScope(module.getId(), packages, processes);
            refreshModules();
            Toast.makeText(this, R.string.xposed_scope_saved, Toast.LENGTH_LONG).show();
        } catch (IOException | RuntimeException e) {
            Toast.makeText(this, getString(R.string.xposed_scope_failed, messageOf(e)),
                    Toast.LENGTH_LONG).show();
        }
    }

    private static String messageOf(Throwable error) {
        String message = error.getMessage();
        return message == null || message.isEmpty() ? error.getClass().getSimpleName() : message;
    }
}
