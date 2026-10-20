package com.boxdebug.layout;

import android.content.Context;
import android.graphics.Color;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.BaseAdapter;
import android.widget.LinearLayout;
import android.widget.ListView;
import android.widget.TextView;

import com.boxdebug.core.HookRecord;
import com.boxdebug.core.HookRegistry;
import com.boxdebug.core.Storage;

import java.util.ArrayList;
import java.util.List;

/** 收藏页：关注的类 + 已 Hook 的方法。 */
public final class FavoritesScreen implements Screen {

    private static final int TYPE_HEADER = 0;
    private static final int TYPE_EMPTY = 1;
    private static final int TYPE_CLASS = 2;
    private static final int TYPE_HOOK = 3;

    private final Context context;
    private final Storage storage;
    private final HookRegistry hooks;
    private final ScreenHost host;

    private final LinearLayout root;
    private final RowAdapter adapter;

    private final Storage.Listener storageListener = this::rebuild;
    private final HookRegistry.Listener hookListener = new HookRegistry.Listener() {
        @Override
        public void onHooksChanged() {
            rebuild();
        }

        @Override
        public void onCallAdded(HookRecord record) {
        }
    };

    public FavoritesScreen(Context context, Storage storage, HookRegistry hooks,
                           ScreenHost host) {
        this.context = context;
        this.storage = storage;
        this.hooks = hooks;
        this.host = host;

        root = new LinearLayout(context);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(Ui.BG);
        root.setPadding(Ui.dp(context, 12), Ui.dp(context, 10),
                Ui.dp(context, 12), Ui.dp(context, 6));

        TextView title = Ui.text(context, "收藏", 15, Ui.TEXT);
        title.setPadding(0, Ui.dp(context, 2), 0, Ui.dp(context, 6));
        root.addView(title);

        ListView list = new ListView(context);
        list.setDivider(null);
        list.setDividerHeight(0);
        list.setSelector(new android.graphics.drawable.ColorDrawable(Color.TRANSPARENT));
        list.setBackgroundColor(Ui.BG);
        list.setCacheColorHint(Color.TRANSPARENT);
        adapter = new RowAdapter();
        list.setAdapter(adapter);
        list.setOnItemClickListener((parent, view, position, id) -> {
            Row row = adapter.getItem(position);
            if (row.type == TYPE_CLASS) {
                host.openClassSearch(row.className);
            } else if (row.type == TYPE_HOOK && row.hook != null) {
                host.showMethodDetail(row.hook.methodData);
            }
        });
        root.addView(list, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        storage.addListener(storageListener);
        hooks.addListener(hookListener);
        rebuild();
    }

    private void rebuild() {
        List<Row> rows = new ArrayList<>();
        List<String> classes = storage.getFollowedClasses();
        rows.add(Row.header("关注的类  " + classes.size()));
        if (classes.isEmpty()) {
            rows.add(Row.empty("暂无关注的类"));
        } else {
            for (String className : classes) {
                rows.add(Row.clazz(className));
            }
        }

        List<HookRecord> records = hooks.getHooks();
        rows.add(Row.header("已 Hook 的方法  " + records.size()));
        if (records.isEmpty()) {
            rows.add(Row.empty("暂无 Hook 方法"));
        } else {
            for (HookRecord record : records) {
                rows.add(Row.hook(record));
            }
        }
        adapter.setRows(rows);
    }

    @Override
    public View getView() {
        return root;
    }

    @Override
    public void onShown() {
        rebuild();
    }

    private final class RowAdapter extends BaseAdapter {

        private final List<Row> rows = new ArrayList<>();

        void setRows(List<Row> values) {
            rows.clear();
            rows.addAll(values);
            notifyDataSetChanged();
        }

        @Override
        public int getCount() {
            return rows.size();
        }

        @Override
        public Row getItem(int position) {
            return rows.get(position);
        }

        @Override
        public long getItemId(int position) {
            return position;
        }

        @Override
        public int getViewTypeCount() {
            return 4;
        }

        @Override
        public int getItemViewType(int position) {
            return getItem(position).type;
        }

        @Override
        public boolean isEnabled(int position) {
            int type = getItem(position).type;
            return type == TYPE_CLASS || type == TYPE_HOOK;
        }

        @Override
        public View getView(int position, View convertView, ViewGroup parent) {
            Row row = getItem(position);
            if (row.type == TYPE_HEADER) {
                TextView header = Ui.text(context, row.title, 11, Ui.TEXT_DIM);
                header.setPadding(0, Ui.dp(context, 16), 0, Ui.dp(context, 8));
                return header;
            }
            if (row.type == TYPE_EMPTY) {
                TextView empty = Ui.text(context, row.title, 12, Ui.TEXT_FAINT);
                empty.setPadding(0, Ui.dp(context, 8), 0, Ui.dp(context, 8));
                return empty;
            }

            LinearLayout rowView = new LinearLayout(context);
            rowView.setOrientation(LinearLayout.HORIZONTAL);
            rowView.setGravity(Gravity.CENTER_VERTICAL);
            rowView.setPadding(Ui.dp(context, 10), Ui.dp(context, 10),
                    Ui.dp(context, 8), Ui.dp(context, 10));
            rowView.setBackground(Ui.background(Ui.SURFACE, Ui.STROKE, 0f));

            if (row.type == TYPE_CLASS) {
                TextView star = Ui.text(context, "★", 16, Ui.TEXT);
                LinearLayout.LayoutParams starParams = new LinearLayout.LayoutParams(
                        Ui.dp(context, 24), ViewGroup.LayoutParams.WRAP_CONTENT);
                starParams.rightMargin = Ui.dp(context, 8);
                rowView.addView(star, starParams);

                TextView name = Ui.text(context, row.className, 13, Ui.TEXT);
                name.setSingleLine(true);
                name.setEllipsize(TextUtils.TruncateAt.MIDDLE);
                rowView.addView(name, new LinearLayout.LayoutParams(0,
                        ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

                TextView action = Ui.smallButton(context, "取消关注");
                action.setOnClickListener(view -> storage.setFollowed(row.className, false));
                rowView.addView(action);
            } else {
                TextView badge = Ui.text(context, "H", 11, Ui.TEXT);
                badge.setGravity(Gravity.CENTER);
                badge.setBackground(Ui.background(Ui.SURFACE_2, 0f));
                LinearLayout.LayoutParams badgeParams = new LinearLayout.LayoutParams(
                        Ui.dp(context, 24), Ui.dp(context, 24));
                badgeParams.rightMargin = Ui.dp(context, 8);
                rowView.addView(badge, badgeParams);

                LinearLayout texts = new LinearLayout(context);
                texts.setOrientation(LinearLayout.VERTICAL);
                TextView name = Ui.text(context, row.hook.displayName(), 12, Ui.TEXT);
                name.setSingleLine(true);
                name.setEllipsize(TextUtils.TruncateAt.MIDDLE);
                TextView hint = Ui.text(context, "点击查看日志", 10, Ui.TEXT_FAINT);
                hint.setPadding(0, Ui.dp(context, 3), 0, 0);
                texts.addView(name);
                texts.addView(hint);
                rowView.addView(texts, new LinearLayout.LayoutParams(0,
                        ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

                TextView action = Ui.smallButton(context, "取消 Hook");
                action.setOnClickListener(view -> hooks.unhook(row.hook.key));
                rowView.addView(action);
            }
            return rowView;
        }
    }

    private static final class Row {
        final int type;
        final String title;
        final String className;
        final HookRecord hook;

        private Row(int type, String title, String className, HookRecord hook) {
            this.type = type;
            this.title = title;
            this.className = className;
            this.hook = hook;
        }

        static Row header(String title) {
            return new Row(TYPE_HEADER, title, null, null);
        }

        static Row empty(String title) {
            return new Row(TYPE_EMPTY, title, null, null);
        }

        static Row clazz(String className) {
            return new Row(TYPE_CLASS, null, className, null);
        }

        static Row hook(HookRecord hook) {
            return new Row(TYPE_HOOK, null, null, hook);
        }
    }
}
