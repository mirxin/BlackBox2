package xin.micro.blackboxa.view.list;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.view.Menu;
import android.view.MenuItem;
import android.view.inputmethod.InputMethodManager;

import androidx.activity.result.ActivityResultLauncher;
import androidx.activity.result.contract.ActivityResultContracts;
import androidx.annotation.Nullable;
import androidx.lifecycle.ViewModelProvider;
import androidx.recyclerview.widget.LinearLayoutManager;

import com.ferfalk.simplesearchview.SimpleSearchView;

import java.util.ArrayList;
import java.util.List;

import xin.micro.blackboxa.R;
import xin.micro.blackboxa.bean.AppInfo;
import xin.micro.blackboxa.databinding.ActivityListBinding;
import xin.micro.blackboxa.util.InjectionUtil;
import xin.micro.blackboxa.util.ViewBindingEx;
import xin.micro.blackboxa.view.base.BaseActivity;

public class ListActivity extends BaseActivity {
    private ActivityListBinding viewBinding;
    private ListAdapter mAdapter;
    private ListViewModel viewModel;
    private List<AppInfo> appList = new ArrayList<>();

    private final ActivityResultLauncher<String> openDocumentedResult = registerForActivityResult(
            new ActivityResultContracts.GetContent(), uri -> {
                if (uri != null) {
                    finishWithResult(uri.toString());
                }
            });

    @Override
    protected void onCreate(@Nullable Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        viewBinding = ActivityListBinding.inflate(getLayoutInflater());
        setContentView(viewBinding.getRoot());

        initToolbar(viewBinding.toolbarLayout.toolbar, R.string.installed_app, true, null);

        mAdapter = new ListAdapter();
        viewBinding.recyclerView.setAdapter(mAdapter);
        viewBinding.recyclerView.setLayoutManager(new LinearLayoutManager(this));

        mAdapter.setOnItemClick((position, binding, data) -> finishWithResult(data.getPackageName()));

        initSearchView();
        initViewModel();
    }

    private void initSearchView() {
        viewBinding.searchView.setOnQueryTextListener(new SimpleSearchView.OnQueryTextListener() {
            @Override
            public boolean onQueryTextChange(String newText) {
                filterApp(newText);
                return true;
            }

            @Override
            public boolean onQueryTextCleared() {
                return true;
            }

            @Override
            public boolean onQueryTextSubmit(String query) {
                return true;
            }
        });
    }

    private void initViewModel() {
        viewModel = new ViewModelProvider(this, InjectionUtil.getListFactory()).get(ListViewModel.class);
        viewModel.previewInstalledList();
        viewModel.getInstallAppList();
        viewBinding.toolbarLayout.toolbar.setTitle(R.string.installed_app);

        viewModel.previewingLiveData.observe(this, value -> {
            if (Boolean.TRUE.equals(value)) {
                viewBinding.stateView.showLoading();
            } else {
                viewBinding.stateView.showContent();
            }
        });

        viewModel.appsLiveData.observe(this, value -> {
            if (value != null) {
                this.appList = value;
                viewBinding.searchView.setQuery("", false);
                filterApp("");
                if (!value.isEmpty()) {
                    viewBinding.stateView.showContent();
                } else {
                    viewBinding.stateView.showEmpty();
                }
            }
        });
    }

    private void filterApp(String newText) {
        List<AppInfo> newList = new ArrayList<>();
        for (AppInfo appInfo : this.appList) {
            if (appInfo.getName().contains(newText) || appInfo.getPackageName().contains(newText)) {
                newList.add(appInfo);
            }
        }
        mAdapter.replaceData(newList);
    }

    private void finishWithResult(String source) {
        Intent intent = getIntent();
        intent.putExtra("source", source);
        setResult(Activity.RESULT_OK, intent);
        InputMethodManager imm = (InputMethodManager) getSystemService(INPUT_METHOD_SERVICE);
        if (getWindow().getDecorView() != null) {
            imm.hideSoftInputFromWindow(getWindow().getDecorView().getWindowToken(), 0);
        }
        finish();
    }

    @Override
    public void onBackPressed() {
        if (viewBinding.searchView.isSearchOpen()) {
            viewBinding.searchView.closeSearch();
        } else {
            super.onBackPressed();
        }
    }

    @Override
    public boolean onOptionsItemSelected(MenuItem item) {
        if (item.getItemId() == R.id.list_choose) {
            openDocumentedResult.launch("application/vnd.android.package-archive");
        }
        return true;
    }

    @Override
    public boolean onCreateOptionsMenu(Menu menu) {
        getMenuInflater().inflate(R.menu.menu_list, menu);
        MenuItem item = menu.findItem(R.id.list_search);
        viewBinding.searchView.setMenuItem(item);
        return true;
    }

    @Override
    protected void onStop() {
        super.onStop();
        viewModel.previewingLiveData.postValue(true);
        viewModel.previewingLiveData.removeObservers(this);
        viewModel.appsLiveData.postValue(null);
        viewModel.appsLiveData.removeObservers(this);
    }
}
