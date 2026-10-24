package xin.micro.blackboxa.widget;

import android.content.Context;
import android.graphics.Color;
import android.text.Editable;
import android.text.InputType;
import android.text.TextUtils;
import android.text.TextWatcher;
import android.util.AttributeSet;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.MenuItem;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.ImageButton;
import android.widget.ImageView;
import android.widget.LinearLayout;

import androidx.annotation.Nullable;
import androidx.appcompat.widget.AppCompatEditText;

import xin.micro.blackboxa.R;

/**
 * 轻量级搜索栏，替代 com.github.Ferfalk:SimpleSearchView。
 * <p>
 * 一个覆盖在 Toolbar 上的横条：返回按钮 + 输入框 + 清空按钮，支持
 * {@link #setMenuItem(MenuItem)} 由菜单项唤出，并对外暴露查询变化/提交回调。
 */
public class SearchView extends LinearLayout {

    /** 查询文本回调。 */
    public interface OnQueryTextListener {
        boolean onQueryTextChange(String newText);

        boolean onQueryTextCleared();

        boolean onQueryTextSubmit(String query);
    }

    private final AppCompatEditText input;
    private final ImageButton clearButton;

    @Nullable
    private OnQueryTextListener listener;

    public SearchView(Context context) {
        this(context, null);
    }

    public SearchView(Context context, @Nullable AttributeSet attrs) {
        this(context, attrs, 0);
    }

    public SearchView(Context context, @Nullable AttributeSet attrs, int defStyleAttr) {
        super(context, attrs, defStyleAttr);
        setOrientation(HORIZONTAL);
        setGravity(Gravity.CENTER_VERTICAL);
        setPadding(dp(4), 0, dp(4), 0);
        setVisibility(GONE);

        ImageButton backButton = createIconButton(context, R.drawable.ic_back, R.string.search_back);
        backButton.setOnClickListener(v -> closeSearch());
        addView(backButton, new LayoutParams(dp(40), dp(40)));

        input = new AppCompatEditText(context);
        input.setSingleLine(true);
        input.setBackground(null);
        input.setHint(R.string.search_hint);
        input.setTextColor(Color.WHITE);
        input.setHintTextColor(0x99FFFFFF);
        input.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16);
        input.setGravity(Gravity.CENTER_VERTICAL);
        input.setInputType(InputType.TYPE_CLASS_TEXT);
        input.setImeOptions(EditorInfo.IME_ACTION_SEARCH);
        input.setPadding(dp(8), 0, dp(8), 0);
        addView(input, new LayoutParams(0, LayoutParams.WRAP_CONTENT, 1f));

        clearButton = createIconButton(context, R.drawable.ic_close, R.string.search_clear);
        clearButton.setVisibility(GONE);
        clearButton.setOnClickListener(v -> {
            if (!TextUtils.isEmpty(input.getText())) {
                input.setText("");
                if (listener != null) {
                    listener.onQueryTextCleared();
                }
            }
        });
        addView(clearButton, new LayoutParams(dp(40), dp(40)));

        input.addTextChangedListener(new TextWatcher() {
            @Override
            public void beforeTextChanged(CharSequence s, int start, int count, int after) {
            }

            @Override
            public void onTextChanged(CharSequence s, int start, int before, int count) {
                clearButton.setVisibility(TextUtils.isEmpty(s) ? GONE : VISIBLE);
            }

            @Override
            public void afterTextChanged(Editable s) {
                if (listener != null) {
                    listener.onQueryTextChange(s.toString());
                }
            }
        });

        input.setOnEditorActionListener((v, actionId, event) -> {
            if (actionId == EditorInfo.IME_ACTION_SEARCH) {
                submitQuery();
                hideKeyboard();
                return true;
            }
            return false;
        });
    }

    public void setOnQueryTextListener(@Nullable OnQueryTextListener listener) {
        this.listener = listener;
    }

    /** 交给菜单项使用，点击菜单项时展开搜索栏。 */
    public void setMenuItem(@Nullable MenuItem item) {
        if (item == null) {
            return;
        }
        item.setOnMenuItemClickListener(menuItem -> {
            openSearch();
            return true;
        });
    }

    public void openSearch() {
        if (isSearchOpen()) {
            return;
        }
        setVisibility(VISIBLE);
        input.requestFocus();
        input.setSelection(input.length());
        post(() -> {
            InputMethodManager imm = getInputMethodManager();
            if (imm != null) {
                imm.showSoftInput(input, InputMethodManager.SHOW_IMPLICIT);
            }
        });
    }

    public void closeSearch() {
        if (!isSearchOpen()) {
            return;
        }
        hideKeyboard();
        input.clearFocus();
        setVisibility(GONE);
    }

    public boolean isSearchOpen() {
        return getVisibility() == VISIBLE;
    }

    public void setQuery(@Nullable CharSequence query, boolean submit) {
        input.setText(query);
        if (query != null && query.length() > 0) {
            input.setSelection(input.length());
        }
        if (submit) {
            submitQuery();
        }
    }

    private void submitQuery() {
        if (listener != null) {
            listener.onQueryTextSubmit(input.getText().toString());
        }
    }

    private ImageButton createIconButton(Context context, int resId, int contentDescription) {
        ImageButton button = new ImageButton(context);
        button.setBackground(null);
        button.setImageResource(resId);
        button.setScaleType(ImageView.ScaleType.CENTER_INSIDE);
        button.setContentDescription(context.getString(contentDescription));
        button.setPadding(dp(8), dp(8), dp(8), dp(8));
        return button;
    }

    private InputMethodManager getInputMethodManager() {
        return (InputMethodManager) getContext().getSystemService(Context.INPUT_METHOD_SERVICE);
    }

    private void hideKeyboard() {
        InputMethodManager imm = getInputMethodManager();
        if (imm != null && getWindowToken() != null) {
            imm.hideSoftInputFromWindow(getWindowToken(), 0);
        }
    }

    @Override
    protected void onDetachedFromWindow() {
        hideKeyboard();
        super.onDetachedFromWindow();
    }

    private int dp(float value) {
        return Math.round(TypedValue.applyDimension(
                TypedValue.COMPLEX_UNIT_DIP, value, getResources().getDisplayMetrics()));
    }
}
