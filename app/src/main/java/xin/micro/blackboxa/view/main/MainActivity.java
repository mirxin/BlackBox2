package xin.micro.blackboxa.view.main;

import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.os.Environment;
import android.view.Menu;
import android.view.MenuItem;
import android.widget.Toast;

import androidx.activity.result.ActivityResultLauncher;
import androidx.activity.result.contract.ActivityResultContracts;
import androidx.annotation.Nullable;

import xin.micro.blackbox.BlackBoxCore;
import xin.micro.blackboxa.R;
import xin.micro.blackboxa.databinding.ActivityMainBinding;
import xin.micro.blackboxa.util.RequestPermissions;
import xin.micro.blackboxa.util.ViewBindingEx;
import xin.micro.blackboxa.view.apps.AppsFragment;
import xin.micro.blackboxa.view.base.BaseActivity;
import xin.micro.blackboxa.view.list.ListActivity;
import xin.micro.blackboxa.view.setting.SettingActivity;

import java.util.ArrayList;
import java.util.List;

public class MainActivity extends BaseActivity {
    private ActivityMainBinding viewBinding;
    private final List<AppsFragment> fragmentList = new ArrayList<>();
    private ViewPagerAdapter mViewPagerAdapter;

    private final ActivityResultLauncher<Intent> apkPathResult = registerForActivityResult(
            new ActivityResultContracts.StartActivityForResult(), result -> {
                if (result.getResultCode() == RESULT_OK && result.getData() != null) {
                    int userId = result.getData().getIntExtra("userId", 0);
                    String source = result.getData().getStringExtra("source");
                    if (source != null) {
                        fragmentList.get(userId).installApk(source);
                    }
                }
            });

    @Override
    protected void onCreate(@Nullable Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        viewBinding = ActivityMainBinding.inflate(getLayoutInflater());
        setContentView(viewBinding.getRoot());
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
        } else if (itemId == R.id.main_qq) {
            Intent intent = new Intent();
            intent.setData(Uri.parse("mqqopensdkapi://bizAgent/qm/qr?url=http%3A%2F%2Fqm.qq.com%2Fcgi-bin%2Fqm%2Fqr%3Ffrom%3Dapp%26p%3Dandroid%26jump_from%3Dwebapi%26k%3DGZQZdUkdM3yv2-VqK-XW8eB6U0Wd5fBX"));
            intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            try {
                startActivity(intent);
            } catch (Exception e) {
                e.printStackTrace();
            }
        }
        return true;
    }
}
