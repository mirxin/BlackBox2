package com.boxdebug.layout;

import android.content.Context;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.InputMethodManager;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

import com.boxdebug.core.ClassSearch;
import com.boxdebug.core.HookRegistry;
import com.boxdebug.core.Storage;

import org.luckypray.dexkit.result.FieldData;
import org.luckypray.dexkit.result.MethodData;

/**
 * 全屏调试面板：顶部跳转栏 + 四个页面。
 *
 * <p>面板本身是 {@link Screen}，也是各页面的 {@link ScreenHost}。弹层直接覆盖在面板上，
 * 这样调用堆栈、方法详情都不会跳出浮窗。</p>
 */
public final class DebugPanel extends FrameLayout implements Screen, ScreenHost {

    private static final String[] TAB_TITLES = {"搜索", "收藏", "日志", "设置"};

    private final Context context;
    private final Storage storage;
    private final HookRegistry hooks;
    private final Runnable onClose;

    private final SearchScreen searchScreen;
    private final FavoritesScreen favoritesScreen;
    private final LogsScreen logsScreen;
    private final SettingsScreen settingsScreen;

    private final TextView title;
    private final FrameLayout content;
    private final NavIconView[] navIcons = new NavIconView[4];

    private Screen currentScreen;
    private int currentTab = -1;
    private InfoSheet infoSheet;
    private DetailSheet detailSheet;

    public DebugPanel(Context context, Storage storage, ClassSearch classSearch,
                      HookRegistry hooks, Runnable onClose) {
        super(context);
        this.context = context;
        this.storage = storage;
        this.hooks = hooks;
        this.onClose = onClose;

        setBackgroundColor(Ui.BG);
        setClickable(true);
        setFocusable(true);

        LinearLayout main = new LinearLayout(context);
        main.setOrientation(LinearLayout.VERTICAL);
        addView(main, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        LinearLayout topBar = new LinearLayout(context);
        topBar.setOrientation(LinearLayout.HORIZONTAL);
        topBar.setGravity(Gravity.CENTER_VERTICAL);
        topBar.setBackgroundColor(Ui.BAR);
        topBar.setPadding(Ui.dp(context, 12), 0, Ui.dp(context, 12), 0);

        TextView close = Ui.text(context, "×", 24, Ui.TEXT_DIM);
        close.setGravity(Gravity.CENTER);
        close.setPadding(0, 0, Ui.dp(context, 10), Ui.dp(context, 2));
        close.setClickable(true);
        close.setOnClickListener(view -> {
            if (onClose != null) {
                onClose.run();
            }
        });
        topBar.addView(close);

        title = Ui.text(context, "BoxDebug", 15, Ui.TEXT);
        title.setSingleLine(true);
        topBar.addView(title, new LinearLayout.LayoutParams(0,
                ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        TextView hint = Ui.text(context, "音量- 隐藏", 10, Ui.TEXT_FAINT);
        topBar.addView(hint);

        main.addView(topBar, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, Ui.dp(context, 46)));

        LinearLayout navBar = new LinearLayout(context);
        navBar.setOrientation(LinearLayout.HORIZONTAL);
        navBar.setBackgroundColor(Ui.BAR);
        navBar.setPadding(0, Ui.dp(context, 2), 0, 0);

        int[] iconIds = {
                NavIconView.ICON_SEARCH,
                NavIconView.ICON_STAR,
                NavIconView.ICON_LOG,
                NavIconView.ICON_SETTINGS
        };
        for (int i = 0; i < iconIds.length; i++) {
            final int tab = i;
            FrameLayout tabView = new FrameLayout(context);
            tabView.setClickable(true);
            NavIconView icon = new NavIconView(context, iconIds[i]);
            icon.setOnClickListener(view -> showTab(tab));
            tabView.addView(icon, new FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
            tabView.setOnClickListener(view -> showTab(tab));
            navIcons[i] = icon;
            navBar.addView(tabView, new LinearLayout.LayoutParams(0,
                    ViewGroup.LayoutParams.MATCH_PARENT, 1f));
        }
        main.addView(navBar, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, Ui.dp(context, 50)));

        main.addView(Ui.divider(context), new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, Math.max(1, Ui.dp(context, 0.7f))));

        content = new FrameLayout(context);
        content.setBackgroundColor(Ui.BG);
        main.addView(content, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        searchScreen = new SearchScreen(context, storage, classSearch, this);
        favoritesScreen = new FavoritesScreen(context, storage, hooks, this);
        logsScreen = new LogsScreen(context, hooks, this);
        settingsScreen = new SettingsScreen(context);

        showTab(TAB_SEARCH);
    }

    @Override
    public void showTab(int tab) {
        if (tab < 0 || tab >= navIcons.length) {
            return;
        }
        closeSheets();
        if (currentScreen != null) {
            currentScreen.onHidden();
        }
        currentTab = tab;
        for (int i = 0; i < navIcons.length; i++) {
            navIcons[i].setActive(i == tab);
        }
        Screen next;
        switch (tab) {
            case TAB_FAVORITES:
                next = favoritesScreen;
                break;
            case TAB_LOGS:
                next = logsScreen;
                break;
            case TAB_SETTINGS:
                next = settingsScreen;
                break;
            case TAB_SEARCH:
            default:
                next = searchScreen;
                break;
        }
        content.removeAllViews();
        currentScreen = next;
        content.addView(next.getView(), new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        title.setText("BoxDebug / " + TAB_TITLES[tab]);
        next.onShown();
    }

    @Override
    public void openClassSearch(String className) {
        if (className == null || className.isEmpty()) {
            return;
        }
        showTab(TAB_SEARCH);
        searchScreen.searchFor(className);
    }

    @Override
    public void showMethodDetail(MethodData methodData) {
        if (methodData == null) {
            return;
        }
        closeSheets();
        detailSheet = new DetailSheet(context, storage, hooks, methodData, null,
                methodData.getDeclaredClassName(), () -> detailSheet = null);
        addSheet(detailSheet);
    }

    @Override
    public void showFieldDetail(FieldData fieldData) {
        if (fieldData == null) {
            return;
        }
        closeSheets();
        detailSheet = new DetailSheet(context, storage, hooks, null, fieldData,
                fieldData.getDeclaredClassName(), () -> detailSheet = null);
        addSheet(detailSheet);
    }

    @Override
    public void showInfo(String titleText, String body) {
        closeSheets();
        infoSheet = new InfoSheet(context, titleText, body, () -> infoSheet = null);
        addSheet(infoSheet);
    }

    private void addSheet(View sheet) {
        addView(sheet, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        sheet.bringToFront();
    }

    private void closeSheets() {
        if (infoSheet != null) {
            InfoSheet sheet = infoSheet;
            infoSheet = null;
            sheet.close();
        }
        if (detailSheet != null) {
            DetailSheet sheet = detailSheet;
            detailSheet = null;
            sheet.close();
        }
    }

    private void hideKeyboard() {
        InputMethodManager manager = (InputMethodManager) context.getSystemService(
                Context.INPUT_METHOD_SERVICE);
        if (manager != null) {
            manager.hideSoftInputFromWindow(content.getWindowToken(), 0);
        }
        content.clearFocus();
    }

    @Override
    public View getView() {
        return this;
    }

    @Override
    public void onShown() {
        if (currentScreen == null) {
            showTab(TAB_SEARCH);
        } else {
            currentScreen.onShown();
        }
    }

    @Override
    public void onHidden() {
        hideKeyboard();
        closeSheets();
        if (currentScreen != null) {
            currentScreen.onHidden();
        }
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        // 浮窗获得焦点后音量键 / 返回键不会再进入 Activity；在根布局统一拦截。
        if (event.getAction() == KeyEvent.ACTION_DOWN
                && event.getKeyCode() == KeyEvent.KEYCODE_VOLUME_DOWN) {
            if (onClose != null) {
                onClose.run();
                return true;
            }
        }
        if (event.getAction() == KeyEvent.ACTION_UP
                && event.getKeyCode() == KeyEvent.KEYCODE_BACK) {
            return onBack();
        }
        return super.dispatchKeyEvent(event);
    }

    @Override
    public boolean onBack() {
        if (infoSheet != null) {
            closeSheets();
            return true;
        }
        if (detailSheet != null) {
            closeSheets();
            return true;
        }
        if (currentScreen != null && currentScreen.onBack()) {
            return true;
        }
        if (currentTab != TAB_SEARCH) {
            showTab(TAB_SEARCH);
            return true;
        }
        if (onClose != null) {
            onClose.run();
            return true;
        }
        return false;
    }
}
