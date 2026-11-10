package xin.micro.blackboxa.view.main;

import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.view.Menu;
import android.view.MenuItem;
import android.widget.Toast;

import androidx.activity.result.ActivityResultLauncher;
import androidx.activity.result.contract.ActivityResultContracts;
import androidx.annotation.Nullable;
import androidx.lifecycle.ViewModelProvider;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.util.ArrayList;
import java.util.List;

import xin.micro.blackbox.BlackBoxCore;
import xin.micro.blackboxa.R;
import xin.micro.blackboxa.databinding.ActivityMainBinding;
import xin.micro.blackboxa.util.RequestPermissions;
import xin.micro.blackboxa.view.apps.AppsFragment;
import xin.micro.blackboxa.view.base.BaseActivity;
import xin.micro.blackboxa.view.list.ListActivity;
import xin.micro.blackboxa.view.link.LinkProcessActivity;
import xin.micro.blackboxa.view.plugins.PluginManagerActivity;
import xin.micro.blackboxa.view.setting.SettingActivity;
import xin.micro.blackboxa.view.xposed.XposedManagerActivity;

public class MainActivity extends BaseActivity {
    private ActivityMainBinding viewBinding;
    private final List<AppsFragment> fragmentList = new ArrayList<>();
    private ViewPagerAdapter mViewPagerAdapter;
    private MainViewModel mainViewModel;

    private final ActivityResultLauncher<Intent> apkPathResult = registerForActivityResult(
            new ActivityResultContracts.StartActivityForResult(), result -> {
                if (result.getResultCode() == RESULT_OK && result.getData() != null) {
                    int userId = result.getData().getIntExtra("userId", 0);
                    String source = result.getData().getStringExtra("source");
                    if (source != null) {
                        installApk(userId, source);
                    }
                }
            });

    private void installApk(int userId, String source) {
        if (userId < 0 || userId >= fragmentList.size()) {
            return;
        }
        // 先切到目标页，让 ViewPager2 按需创建/恢复对应 Fragment
        viewBinding.viewPager.setCurrentItem(userId, false);
        // 不直接调用 Fragment 实例方法：它在 ViewPager2 回收或 Activity 重建后可能未 attach，
        // 通过 Activity 作用域的 ViewModel 把请求交给真正 attach 且 userID 匹配的 Fragment
        mainViewModel.requestInstall(userId, source);
    }

    @Override
    protected void onCreate(@Nullable Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        viewBinding = ActivityMainBinding.inflate(getLayoutInflater());
        setContentView(viewBinding.getRoot());
        mainViewModel = new ViewModelProvider(this).get(MainViewModel.class);
        RequestPermissions.requestIfNeeded(this, true, granted -> {
            if (!granted) {
                Toast.makeText(this, "未授予必要权限，应用将退出", Toast.LENGTH_SHORT).show();
            }
        });
        initToolbar(viewBinding.toolbarLayout.toolbar, R.string.app_name, false, null);
        initViewPager();
        initFab();
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.R) {
            try {
                if (Environment.isExternalStorageManager()) {
                    // 已获得所有文件访问权限，可在此处继续需要的操作
                } else {
                    Toast.makeText(this, "请授予“所有文件访问权限”以保存日志", Toast.LENGTH_SHORT).show();
                }
            } catch (Exception ignored) {
            }
        }
    }

    private void initViewPager() {
        List<xin.micro.blackbox.server.user.BUserInfo> userList = BlackBoxCore.get().getUsers();
        for (xin.micro.blackbox.server.user.BUserInfo user : userList) {
            fragmentList.add(new AppsFragment(user.id));
        }
        fragmentList.add(new AppsFragment(userList.size()));

        mViewPagerAdapter = new ViewPagerAdapter(this);
        mViewPagerAdapter.replaceData(fragmentList);
        viewBinding.viewPager.setAdapter(mViewPagerAdapter);
        viewBinding.dotsIndicator.setViewPager2(viewBinding.viewPager);
    }

    private void initFab() {
        viewBinding.fab.setOnClickListener(v -> {
            int userId = viewBinding.viewPager.getCurrentItem();
            Intent intent = new Intent(this, ListActivity.class);
            intent.putExtra("userId", userId);
            apkPathResult.launch(intent);
        });
    }

    public void scanUser() {
        List<xin.micro.blackbox.server.user.BUserInfo> userList = BlackBoxCore.get().getUsers();
        if (fragmentList.size() == userList.size()) {
            fragmentList.add(new AppsFragment(fragmentList.size()));
        } else if (fragmentList.size() > userList.size() + 1) {
            fragmentList.remove(fragmentList.size() - 1);
        }
        if (mViewPagerAdapter != null) {
            mViewPagerAdapter.notifyDataSetChanged();
        }
    }

    @Override
    public boolean onCreateOptionsMenu(Menu menu) {
        getMenuInflater().inflate(R.menu.menu_main, menu);
        return true;
    }

    @Override
    public boolean onOptionsItemSelected(MenuItem item) {
        int itemId = item.getItemId();
        if (itemId == R.id.main_git) {
            Intent intent = new Intent(Intent.ACTION_VIEW, Uri.parse("https://github.com/nnjun/BlackBox"));
            startActivity(intent);
        } else if (itemId == R.id.main_setting) {
            Intent intent = new Intent(this, SettingActivity.class);
            startActivity(intent);
        } else if (itemId == R.id.main_link_process) {
            startActivity(new Intent(this, LinkProcessActivity.class));
        } else if (itemId == R.id.main_plugins) {
            startActivity(new Intent(this, PluginManagerActivity.class));
        } else if (itemId == R.id.main_xposed) {
            startActivity(new Intent(this, XposedManagerActivity.class));
        } else if (itemId == R.id.main_exit) {
            // 1. 通知所有子进程主动退出（:black / :vat 等）
            // Intent exitIntent = new Intent("xin.micro.blackbox.ACTION_EXIT");
            // exitIntent.setPackage(getPackageName());
            // sendBroadcast(exitIntent);

            // 2. 给子进程一点时间处理 stopSelf / stopForeground
            // new Handler(Looper.getMainLooper()).postDelayed(() -> {
            //     // 3. 关闭当前 Activity 栈
            //     finishAffinity();

            //     // 4. 兜底：杀掉同 uid 的所有进程（含 :black、:vat）
                killSameUidProcesses();

            //     // 5. 杀掉自己 + 退出 JVM
            //     android.os.Process.killProcess(android.os.Process.myPid());
            //     System.exit(0);
            // }, 500);
        }
        return true;
    }

    private void killSameUidProcesses() {
        int myUid = android.os.Process.myUid();
        int myPid = android.os.Process.myPid();
        String daemonProcessName = getPackageName()
            + getString(xin.micro.blackbox.R.string.black_box_service_name);
        File procDir = new File("/proc");
        File[] files = procDir.listFiles();
        if (files == null)
            return;
        for (File f : files) {
            if (!f.isDirectory())
                continue;
            try {
                int pid = Integer.parseInt(f.getName());
                if (pid == myPid)
                    continue;
                try (BufferedReader br = new BufferedReader(
                        new FileReader(new File(f, "status")))) {
                    String line;
                    while ((line = br.readLine()) != null) {
                        if (line.startsWith("Uid:")) {
                            String[] parts = line.trim().split("\\s+");
                            if (parts.length > 1 && Integer.parseInt(parts[1]) == myUid
                                    && !isDaemonProcess(f, daemonProcessName)) {
                                try {
                                    new ProcessBuilder("kill", "-9", String.valueOf(pid))
                                            .redirectErrorStream(true)
                                            .start()
                                            .waitFor();
                                } catch (Exception ignored) {
                                }
                            }
                            break;
                        }
                    }
                }
            } catch (Exception ignored) {
            }
        }
    }

    private boolean isDaemonProcess(File processDir, String daemonProcessName) {
        try (BufferedReader reader = new BufferedReader(
                new FileReader(new File(processDir, "cmdline")))) {
            String processName = reader.readLine();
            if (processName == null)
                return false;
            int separator = processName.indexOf('\0');
            if (separator >= 0)
                processName = processName.substring(0, separator);
            return daemonProcessName.equals(processName);
        } catch (Exception ignored) {
            return false;
        }
    }
}
