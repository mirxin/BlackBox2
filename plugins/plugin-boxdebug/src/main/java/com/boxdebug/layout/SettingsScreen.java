package com.boxdebug.layout;

import android.content.Context;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import com.boxdebug.core.NativeDebug;
import com.boxdebug.core.SavedAddress;
import com.boxdebug.core.Storage;
import com.boxdebug.nativebridge.NativeBridge;

import java.util.List;

/**
 * 设置页：空间偏好、native 库状态、已记录的地址清理。
 *
 * <p>刻意做得很薄——插件没有太多可配置项，把能自检的信息摆出来比放一堆开关更有用。</p>
 */
public final class SettingsScreen implements Screen {

    private final Context context;
    private final Storage storage;
    private final NativeDebug nativeDebug;
    private final ScreenHost host;

    private final ScrollView root;
    private final LinearLayout content;

    public SettingsScreen(Context context, Storage storage, NativeDebug nativeDebug,
                          ScreenHost host) {
        this.context = context;
        this.storage = storage;
        this.nativeDebug = nativeDebug;
        this.host = host;

        root = new ScrollView(context);
        root.setBackgroundColor(Ui.BG);
        content = new LinearLayout(context);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setPadding(Ui.dp(context, 14), Ui.dp(context, 14),
                Ui.dp(context, 14), Ui.dp(context, 14));
        root.addView(content, new ScrollView.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
    }

    @Override
    public void onShown() {
        rebuild();
    }

    private void rebuild() {
        content.removeAllViews();

        section("空间");
        row("默认空间", storage.getSpace() == Storage.SPACE_NATIVE ? "Native" : "Java");
        action("切换到 " + (storage.getSpace() == Storage.SPACE_NATIVE ? "Java" : "Native")
                + " 空间", () -> host.showSpace(storage.getSpace() == Storage.SPACE_NATIVE
                ? Storage.SPACE_JAVA : Storage.SPACE_NATIVE));

        section("Native");
        boolean available = NativeBridge.isAvailable();
        row("native 库", available ? "已加载 libboxdebug.so" : "未加载（不支持当前 ABI）");
        row("Hook 槽位", available ? String.valueOf(NativeBridge.maxHooks()) : "—");
        row("已 Hook", nativeDebug.getHooks().size() + " 个");

        section("记录");
        List<SavedAddress> saved = storage.getSavedAddresses();
        row("记录的地址", saved.size() + " 个");
        action("清空记录的地址", () -> {
            for (SavedAddress address : saved) {
                storage.removeAddress(address.address);
            }
            rebuild();
        });
        action("清空 Hook 调用记录", () -> {
            nativeDebug.clearCalls();
            rebuild();
        });

        section("说明");
        row("显示浮窗", "音量+ 显示，音量- 隐藏");
        row("Java Hook", "由 LSPlant 提供，见搜索页");
        row("Native Hook", "由自带 Dobby 提供，最多 "
                + (available ? NativeBridge.maxHooks() : 0) + " 个槽位");
    }

    private void section(String title) {
        TextView view = Ui.text(context, title, 11, Ui.TEXT_FAINT);
        view.setPadding(0, Ui.dp(context, 14), 0, Ui.dp(context, 6));
        content.addView(view);
    }

    private void row(String label, String value) {
        LinearLayout row = new LinearLayout(context);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(Ui.dp(context, 10), Ui.dp(context, 11),
                Ui.dp(context, 10), Ui.dp(context, 11));
        row.setBackground(Ui.background(Ui.SURFACE, Ui.STROKE, 0f));

        TextView name = Ui.text(context, label, 13, Ui.TEXT);
        row.addView(name, new LinearLayout.LayoutParams(0,
                ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        TextView info = Ui.mono(context, value, 11, Ui.TEXT_DIM);
        info.setSingleLine(true);
        info.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);
        row.addView(info);

        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        params.bottomMargin = Math.max(1, Ui.dp(context, 1));
        content.addView(row, params);
    }

    private void action(String label, Runnable runnable) {
        TextView button = Ui.button(context, label);
        button.setMinHeight(Ui.dp(context, 42));
        button.setOnClickListener(view -> runnable.run());
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, Ui.dp(context, 42));
        params.topMargin = Ui.dp(context, 8);
        content.addView(button, params);
    }

    @Override
    public View getView() {
        return root;
    }
}
