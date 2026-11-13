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
import com.boxdebug.core.MemorySearch;
import com.boxdebug.core.NativeDebug;
import com.boxdebug.core.Storage;
import com.boxdebug.core.ValueType;

import org.luckypray.dexkit.result.FieldData;
import org.luckypray.dexkit.result.MethodData;

/**
 * 全屏调试面板：顶部标题栏 + 空间切换 + 四个页面。
 *
 * <p>Java 空间看类、Hook Java 方法；Native 空间看 so 库、Hook 原生函数、搜内存。
 * 两个空间的标签页用同一组下标，只有图标和标题跟着变；设置页两个空间共用。</p>
 */
public final class DebugPanel extends FrameLayout implements Screen, ScreenHost {

    private static final String[] JAVA_TITLES = {"搜索", "收藏", "日志", "设置"};
    private static final String[] NATIVE_TITLES = {"so 库", "Native Hook", "内存", "设置"};

    private static final int[] JAVA_ICONS = {
            NavIconView.ICON_SEARCH,
            NavIconView.ICON_STAR,
            NavIconView.ICON_LOG,
            NavIconView.ICON_SETTINGS
    };
    private static final int[] NATIVE_ICONS = {
            NavIconView.ICON_MODULE,
            NavIconView.ICON_HOOK,
            NavIconView.ICON_MEMORY,
            NavIconView.ICON_SETTINGS
    };

    private final Context context;
    private final Storage storage;
    private final HookRegistry hooks;
    private final NativeDebug nativeDebug;
    private final MemorySearch memorySearch;
    private final Runnable onClose;

    private final SearchScreen searchScreen;
    private final FavoritesScreen favoritesScreen;
    private final LogsScreen logsScreen;
    private final ModulesScreen modulesScreen;
    private final NativeHooksScreen nativeHooksScreen;
    private final MemoryScreen memoryScreen;
    private final SettingsScreen settingsScreen;

    private final TextView title;
    private final TextView javaTab;
    private final TextView nativeTab;
    private final FrameLayout content;
    private final NavIconView[] navIcons = new NavIconView[4];

    private Screen currentScreen;
    private int currentTab = -1;
    private int space;
    private Sheet sheet;

    public DebugPanel(Context context, Storage storage, ClassSearch classSearch,
                      HookRegistry hooks, NativeDebug nativeDebug, MemorySearch memorySearch,
                      Runnable onClose) {
        super(context);
        this.context = context;
        this.storage = storage;
        this.hooks = hooks;
        this.nativeDebug = nativeDebug;
        this.memorySearch = memorySearch;
        this.onClose = onClose;
        this.space = storage.getSpace();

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
        topBar.setPadding(Ui.dp(context, 12), 0, Ui.dp(context, 8), 0);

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

        javaTab = spaceTab("Java", Storage.SPACE_JAVA);
        topBar.addView(javaTab);
        nativeTab = spaceTab("Native", Storage.SPACE_NATIVE);
        topBar.addView(nativeTab, spaced());

        main.addView(topBar, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, Ui.dp(context, 46)));

        LinearLayout navBar = new LinearLayout(context);
        navBar.setOrientation(LinearLayout.HORIZONTAL);
        navBar.setBackgroundColor(Ui.BAR);
        navBar.setPadding(0, Ui.dp(context, 2), 0, 0);
        for (int i = 0; i < navIcons.length; i++) {
            final int tab = i;
            FrameLayout tabView = new FrameLayout(context);
            tabView.setClickable(true);
            NavIconView icon = new NavIconView(context, JAVA_ICONS[i]);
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
        modulesScreen = new ModulesScreen(context, nativeDebug, this);
        nativeHooksScreen = new NativeHooksScreen(context, nativeDebug, this);
        memoryScreen = new MemoryScreen(context, memorySearch, storage, this);
        settingsScreen = new SettingsScreen(context, storage, nativeDebug, this);

        applySpaceChrome();
        showTab(0);
    }

    private TextView spaceTab(String label, int target) {
        TextView view = Ui.text(context, label, 12, Ui.TEXT_FAINT);
        view.setGravity(Gravity.CENTER);
        view.setPadding(Ui.dp(context, 10), Ui.dp(context, 5),
                Ui.dp(context, 10), Ui.dp(context, 5));
        view.setClickable(true);
        view.setOnClickListener(v -> showSpace(target));
        return view;
    }

    private LinearLayout.LayoutParams spaced() {
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        params.leftMargin = Ui.dp(context, 4);
        return params;
    }

    private void applySpaceChrome() {
        boolean nativeSpace = space == Storage.SPACE_NATIVE;
        javaTab.setBackground(Ui.background(nativeSpace ? Ui.BAR : Ui.SURFACE_2, 0f));
        javaTab.setTextColor(nativeSpace ? Ui.TEXT_FAINT : Ui.TEXT);
        nativeTab.setBackground(Ui.background(nativeSpace ? Ui.SURFACE_2 : Ui.BAR, 0f));
        nativeTab.setTextColor(nativeSpace ? Ui.TEXT : Ui.TEXT_FAINT);
        int[] icons = nativeSpace ? NATIVE_ICONS : JAVA_ICONS;
        for (int i = 0; i < navIcons.length; i++) {
            navIcons[i].setIcon(icons[i]);
        }
    }

    @Override
    public void showSpace(int newSpace) {
        if (newSpace != Storage.SPACE_JAVA && newSpace != Storage.SPACE_NATIVE) {
            return;
        }
        if (newSpace == space) {
            return;
        }
        space = newSpace;
        storage.setSpace(newSpace);
        applySpaceChrome();
        // 设置页在两个空间里都存在，停留原处比跳回第一个标签更顺手。
        showTab(currentTab == TAB_SETTINGS ? TAB_SETTINGS : 0);
    }

    @Override
    public int getSpace() {
        return space;
    }

    @Override
    public void showTab(int tab) {
        if (tab < 0 || tab >= navIcons.length) {
            return;
        }
        closeSheet();
        if (currentScreen != null) {
            currentScreen.onHidden();
        }
        currentTab = tab;
        for (int i = 0; i < navIcons.length; i++) {
            navIcons[i].setActive(i == tab);
        }
        boolean nativeSpace = space == Storage.SPACE_NATIVE;
        Screen next;
        if (nativeSpace) {
            switch (tab) {
                case TAB_NATIVE_HOOKS:
                    next = nativeHooksScreen;
                    break;
                case TAB_MEMORY:
                    next = memoryScreen;
                    break;
                case TAB_SETTINGS:
                    next = settingsScreen;
                    break;
                case TAB_MODULES:
                default:
                    next = modulesScreen;
                    break;
            }
        } else {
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
        }
        content.removeAllViews();
        currentScreen = next;
        content.addView(next.getView(), new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        String[] titles = nativeSpace ? NATIVE_TITLES : JAVA_TITLES;
        title.setText("BoxDebug / " + (nativeSpace ? "Native" : "Java")
                + " / " + titles[tab]);
        next.onShown();
    }

    @Override
    public void openClassSearch(String className) {
        if (className == null || className.isEmpty()) {
            return;
        }
        if (space != Storage.SPACE_JAVA) {
            showSpace(Storage.SPACE_JAVA);
        }
        showTab(TAB_SEARCH);
        searchScreen.searchFor(className);
    }

    @Override
    public void openMemory(long address, ValueType type) {
        if (space != Storage.SPACE_NATIVE) {
            showSpace(Storage.SPACE_NATIVE);
        }
        showTab(TAB_MEMORY);
        memoryScreen.openMemory(address, type);
    }

    @Override
    public void showMethodDetail(MethodData methodData) {
        if (methodData == null) {
            return;
        }
        showSheet(new DetailSheet(context, storage, hooks, methodData, null,
                methodData.getDeclaredClassName(), this::closeSheet));
    }

    @Override
    public void showFieldDetail(FieldData fieldData) {
        if (fieldData == null) {
            return;
        }
        showSheet(new DetailSheet(context, storage, hooks, null, fieldData,
                fieldData.getDeclaredClassName(), this::closeSheet));
    }

    @Override
    public void showInfo(String titleText, String body) {
        showSheet(new InfoSheet(context, titleText, body, this::closeSheet));
    }

    @Override
    public void showSheet(Sheet sheet) {
        closeSheet();
        this.sheet = sheet;
        addSheet(sheet);
    }

    private void addSheet(Sheet target) {
        addView(target.getView(), new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        target.getView().bringToFront();
    }

    /** 弹层自己点背景关闭时不会通知面板，这里把已经脱离父容器的引用清掉。 */
    private void pruneSheet() {
        if (sheet != null && sheet.getView().getParent() == null) {
            sheet = null;
        }
    }

    private void closeSheet() {
        if (sheet != null) {
            Sheet current = sheet;
            sheet = null;
            current.close();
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
        pruneSheet();
        if (currentScreen == null) {
            showTab(0);
        } else {
            currentScreen.onShown();
        }
    }

    @Override
    public void onHidden() {
        hideKeyboard();
        closeSheet();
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
        pruneSheet();
        if (sheet != null) {
            closeSheet();
            return true;
        }
        if (currentScreen != null && currentScreen.onBack()) {
            return true;
        }
        if (currentTab != 0) {
            showTab(0);
            return true;
        }
        if (onClose != null) {
            onClose.run();
            return true;
        }
        return false;
    }
}
