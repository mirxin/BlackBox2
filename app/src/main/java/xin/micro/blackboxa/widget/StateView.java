package xin.micro.blackboxa.widget;

import android.content.Context;
import android.graphics.Color;
import android.graphics.drawable.Drawable;
import android.util.AttributeSet;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.LayoutInflater;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.ProgressBar;

import androidx.annotation.Nullable;

import xin.micro.blackboxa.R;

/**
 * 轻量级状态容器，替代 com.github.nukc:StateView。
 * <p>
 * 覆盖在内容之上的全屏层，支持加载中与空数据两种状态。原库在本项目中只用到
 * {@code showLoading/showContent/showEmpty}，因此这里仅实现这几种状态。
 */
public class StateView extends FrameLayout {

    private View loadingView;
    private View emptyView;

    public StateView(Context context) {
        this(context, null);
    }

    public StateView(Context context, @Nullable AttributeSet attrs) {
        this(context, attrs, 0);
    }

    public StateView(Context context, @Nullable AttributeSet attrs, int defStyleAttr) {
        super(context, attrs, defStyleAttr);
        init();
    }

    private void init() {
        // 保证状态层盖在后面的内容（如同级 RecyclerView）之上
        setClickable(true);
        setElevation(dp(1));

        ProgressBar progressBar = new ProgressBar(getContext());
        progressBar.setIndeterminate(true);
        Drawable indeterminate = progressBar.getIndeterminateDrawable();
        if (indeterminate != null) {
            indeterminate.mutate();
            indeterminate.setTint(Color.WHITE);
        }
        loadingView = progressBar;
        addView(loadingView, new LayoutParams(
                LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT, Gravity.CENTER));

        emptyView = LayoutInflater.from(getContext()).inflate(R.layout.base_empty, this, false);
        addView(emptyView, new LayoutParams(
                LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT));

        setVisibility(GONE);
    }

    public void showLoading() {
        showView(loadingView);
    }

    public void showEmpty() {
        showView(emptyView);
    }

    public void showContent() {
        setVisibility(GONE);
        setClickable(false);
    }

    private void showView(View target) {
        if (target == null) {
            return;
        }
        if (getVisibility() != VISIBLE) {
            setVisibility(VISIBLE);
        }
        setClickable(true);
        loadingView.setVisibility(target == loadingView ? VISIBLE : GONE);
        emptyView.setVisibility(target == emptyView ? VISIBLE : GONE);
    }

    private float dp(float value) {
        return TypedValue.applyDimension(
                TypedValue.COMPLEX_UNIT_DIP, value, getResources().getDisplayMetrics());
    }
}
