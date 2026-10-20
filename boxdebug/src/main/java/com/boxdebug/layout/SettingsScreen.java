package com.boxdebug.layout;

import android.content.Context;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.TextView;

/** 设置页：当前没有可配置项。 */
public final class SettingsScreen implements Screen {

    private final FrameLayout root;

    public SettingsScreen(Context context) {
        root = new FrameLayout(context);
        root.setBackgroundColor(Ui.BG);
        TextView text = Ui.text(context, "暂无设置项目", 14, Ui.TEXT_DIM);
        text.setGravity(Gravity.CENTER);
        root.addView(text, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
    }

    @Override
    public View getView() {
        return root;
    }

    @Override
    public void onShown() {
    }
}
