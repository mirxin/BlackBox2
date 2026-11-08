package xin.micro.blackboxa.view.link;

import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import androidx.appcompat.app.AlertDialog;
import androidx.appcompat.widget.Toolbar;
import androidx.recyclerview.widget.LinearLayoutManager;
import androidx.recyclerview.widget.RecyclerView;

import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

import xin.micro.blackboxa.R;
import xin.micro.blackboxa.data.LinkProcess;
import xin.micro.blackboxa.data.LinkRepository;
import xin.micro.blackboxa.view.base.BaseActivity;

/**
 * 已注册进程页：查看所有连上 native link 的虚拟进程，并对单个或多个进程发远程
 * 自杀请求。
 *
 * <p>数据来自宿主 :black 进程里 native link 注册表（{@code link_service.cpp}），经
 * {@link LinkRepository} 的跨进程调用拿到。注册走的是 native 的 socket 通道，所以
 * 有 ART 的访客进程、exec 出来的 {@code sh} / {@code logcat}、以及 fork 出来的子进程
 * 都会出现在这里。
 *
 * <p>所有跨进程调用都在后台线程执行：{@code ProviderCall} 最坏会重试 5 次，放主线程
 * 会直接 ANR。
 */
public class LinkProcessActivity extends BaseActivity {

    private final List<LinkProcess> processes = new ArrayList<>();
    private final ExecutorService executor = Executors.newSingleThreadExecutor();
    private final Handler mainHandler = new Handler(Looper.getMainLooper());

    private LinkProcessAdapter adapter;
    private TextView emptyView;
    private TextView summaryView;
    private Button quitAllButton;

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
        initToolbar(toolbar, R.string.link_process_title, true, null);

        LinearLayout actionRow = new LinearLayout(this);
        actionRow.setOrientation(LinearLayout.HORIZONTAL);

        Button refreshButton = new Button(this);
        refreshButton.setText(R.string.link_process_refresh);
        refreshButton.setOnClickListener(view -> refresh());
        actionRow.addView(refreshButton, new LinearLayout.LayoutParams(0,
                LinearLayout.LayoutParams.WRAP_CONTENT, 1));

        quitAllButton = new Button(this);
        quitAllButton.setText(R.string.link_process_quit_all);
        quitAllButton.setOnClickListener(view -> confirmQuitAll());
        actionRow.addView(quitAllButton, new LinearLayout.LayoutParams(0,
                LinearLayout.LayoutParams.WRAP_CONTENT, 1));

        root.addView(actionRow, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));

        summaryView = new TextView(this);
        summaryView.setPadding(16, 8, 16, 8);
        summaryView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        summaryView.setTextColor(getColor(R.color.plugin_disabled));
        root.addView(summaryView, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));

        emptyView = new TextView(this);
        emptyView.setText(R.string.link_process_empty);
        emptyView.setGravity(Gravity.CENTER);
        emptyView.setVisibility(View.GONE);
        root.addView(emptyView, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));

        RecyclerView recyclerView = new RecyclerView(this);
        recyclerView.setLayoutManager(new LinearLayoutManager(this));
        adapter = new LinkProcessAdapter();
        adapter.setOnQuitListener(this::confirmQuit);
        recyclerView.setAdapter(adapter);
        root.addView(recyclerView, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, 0, 1));

        setContentView(root);
        refresh();
    }

    @Override
    protected void onResume() {
        super.onResume();
        // 回到前台时刷新一次：期间可能有进程退出或新进程被拉起。
        refresh();
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        executor.shutdownNow();
    }

    /** 后台拉取注册表，主线程更新 UI。 */
    private void refresh() {
        summaryView.setText(R.string.link_process_loading);
        executor.execute(() -> {
            LinkRepository.invalidate();
            List<LinkProcess> loaded = LinkRepository.getProcesses();
            mainHandler.post(() -> {
                if (isFinishing() || isDestroyed()) {
                    return;
                }
                processes.clear();
                processes.addAll(loaded);
                adapter.replaceData(processes);
                boolean empty = processes.isEmpty();
                emptyView.setVisibility(empty ? View.VISIBLE : View.GONE);
                quitAllButton.setEnabled(!empty);
                summaryView.setText(getString(R.string.link_process_summary, processes.size()));
            });
        });
    }

    private void confirmQuit(LinkProcess process) {
        new AlertDialog.Builder(this)
                .setTitle(R.string.link_process_quit_title)
                .setMessage(getString(R.string.link_process_quit_message, process.displayName(),
                        process.pid))
                .setNegativeButton(android.R.string.cancel, null)
                .setPositiveButton(R.string.link_process_quit, (dialog, which) -> quit(process.pid))
                .show();
    }

    private void confirmQuitAll() {
        if (processes.isEmpty()) {
            return;
        }
        new AlertDialog.Builder(this)
                .setTitle(R.string.link_process_quit_all_title)
                .setMessage(getString(R.string.link_process_quit_all_message, processes.size()))
                .setNegativeButton(android.R.string.cancel, null)
                .setPositiveButton(R.string.link_process_quit_all, (dialog, which) -> quit(0))
                .show();
    }

    /**
     * 发自杀请求。pid <= 0 表示广播。
     *
     * <p>注意 semantics：返回的是「成功送达数」而不是「已经退出的进程数」—— 对方收到
     * 请求后会自己走 native 退出流程（{@code kClientQuit} 回包之后 terminate），因此
     * 这里只能提示"已发送"，稍后刷新列表确认。
     */
    private void quit(int pid) {
        executor.execute(() -> {
            int delivered = pid <= 0 ? LinkRepository.quitAll() : LinkRepository.quit(pid);
            mainHandler.post(() -> {
                if (isFinishing() || isDestroyed()) {
                    return;
                }
                if (delivered > 0) {
                    Toast.makeText(this, getString(R.string.link_process_quit_sent, delivered),
                            Toast.LENGTH_SHORT).show();
                } else {
                    Toast.makeText(this, R.string.link_process_quit_failed, Toast.LENGTH_SHORT)
                            .show();
                }
                // 退出是异步的：给对端一点时间，再拉一次列表。
                mainHandler.postDelayed(this::refresh, 500);
            });
        });
    }
}
