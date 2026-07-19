package xin.micro.blackboxa.view.apps;

import android.os.Bundle;
import android.text.TextUtils;
import android.view.LayoutInflater;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Toast;

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import androidx.fragment.app.Fragment;
import androidx.lifecycle.ViewModelProvider;
import androidx.recyclerview.widget.GridLayoutManager;

import android.app.ProgressDialog;

import xin.micro.blackboxa.databinding.FragmentAppsBinding;
import xin.micro.blackboxa.util.InjectionUtil;
import xin.micro.blackboxa.util.LoadingUtil;
import xin.micro.blackboxa.util.ToastEx;
import xin.micro.blackboxa.util.ViewBindingEx;
import xin.micro.blackboxa.view.main.MainActivity;

public class AppsFragment extends Fragment {
    private final int userID;
    private AppsViewModel viewModel;
    private AppsAdapter mAdapter;
    private FragmentAppsBinding viewBinding;
    private ProgressDialog loadingDialog;

    public AppsFragment() {
        this(0);
    }

    public AppsFragment(int userID) {
        this.userID = userID;
    }

    @Override
    public void onCreate(@Nullable Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        viewModel = new ViewModelProvider(this, InjectionUtil.getAppsFactory()).get(AppsViewModel.class);
    }

    @Nullable
    @Override
    public View onCreateView(@NonNull LayoutInflater inflater, @Nullable ViewGroup container, @Nullable Bundle savedInstanceState) {
        viewBinding = FragmentAppsBinding.inflate(inflater, container, false);
        mAdapter = new AppsAdapter();
        viewBinding.recyclerView.setAdapter(mAdapter);
        viewBinding.recyclerView.setLayoutManager(new GridLayoutManager(requireContext(), 4));
        viewBinding.stateView.showEmpty();

        mAdapter.setOnItemClick((position, binding, data) -> {
            showLoading();
            viewModel.launchApk(data.getPackageName(), userID);
        });

        mAdapter.setOnItemLongClick((position, binding, data) -> unInstallApk(data.getPackageName()));
        return viewBinding.getRoot();
    }

    @Override
    public void onStart() {
        super.onStart();
        viewBinding.stateView.showLoading();
        viewModel.getInstalledApps(userID);
        viewModel.appsLiveData.observe(this, apps -> {
            if (apps != null) {
                mAdapter.replaceData(apps);
                if (apps.isEmpty()) {
                    viewBinding.stateView.showEmpty();
                } else {
                    viewBinding.stateView.showContent();
                }
            } else {
                viewBinding.stateView.showEmpty();
            }
        });

        viewModel.resultLiveData.observe(this, result -> {
            if (!TextUtils.isEmpty(result)) {
                hideLoading();
                ToastEx.toast(requireContext(), result);
                viewModel.getInstalledApps(userID);
                scanUser();
            }
        });

        viewModel.launchLiveData.observe(this, launched -> {
            if (launched != null) {
                hideLoading();
                if (!launched) {
                    Toast.makeText(requireContext(), "启动失败", Toast.LENGTH_LONG).show();
                }
            }
        });
    }

    @Override
    public void onStop() {
        super.onStop();
        viewModel.appsLiveData.setValue(null);
        viewModel.appsLiveData.removeObservers(this);
        viewModel.resultLiveData.setValue(null);
        viewModel.resultLiveData.removeObservers(this);
        viewModel.launchLiveData.setValue(null);
        viewModel.launchLiveData.removeObservers(this);
    }

    private void unInstallApk(String packageName) {
        new androidx.appcompat.app.AlertDialog.Builder(requireContext())
                .setTitle("卸载软件")
                .setMessage("是否卸载该软件，卸载后相关数据将被清除？")
                .setPositiveButton("确定", (dialog, which) -> {
                    showLoading();
                    viewModel.unInstall(packageName, userID);
                })
                .setNegativeButton("取消", null)
                .show();
    }

    public void installApk(String source) {
        showLoading();
        viewModel.install(source, userID);
    }

    private void scanUser() {
        ((MainActivity) requireActivity()).scanUser();
    }

    private void showLoading() {
        if (loadingDialog == null) {
            loadingDialog = LoadingUtil.createLoadingDialog(requireContext());
        }
        LoadingUtil.showLoading(loadingDialog);
    }

    private void hideLoading() {
        LoadingUtil.hideLoading(loadingDialog);
    }
}
