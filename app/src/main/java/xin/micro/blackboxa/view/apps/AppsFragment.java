package xin.micro.blackboxa.view.apps;

import android.app.ProgressDialog;
import android.content.Context;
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

import xin.micro.blackboxa.databinding.FragmentAppsBinding;
import xin.micro.blackboxa.util.InjectionUtil;
import xin.micro.blackboxa.util.LoadingUtil;
import xin.micro.blackboxa.util.ToastEx;
import xin.micro.blackboxa.view.main.MainActivity;
import xin.micro.blackboxa.view.main.MainViewModel;

public class AppsFragment extends Fragment {
    private static final String ARG_USER_ID = "arg_user_id";

    private int userID;
    private AppsViewModel viewModel;
    private MainViewModel mainViewModel;
    private AppsAdapter mAdapter;
    private FragmentAppsBinding viewBinding;
    private ProgressDialog loadingDialog;

    public AppsFragment() {
    }

    public AppsFragment(int userID) {
        Bundle args = new Bundle();
        args.putInt(ARG_USER_ID, userID);
        setArguments(args);
    }

    @Override
    public void onCreate(@Nullable Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        if (getArguments() != null) {
            userID = getArguments().getInt(ARG_USER_ID, 0);
        }
        viewModel = new ViewModelProvider(this, InjectionUtil.getAppsFactory()).get(AppsViewModel.class);
        mainViewModel = new ViewModelProvider(requireActivity()).get(MainViewModel.class);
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
                Context context = getContext();
                if (context != null) {
                    ToastEx.toast(context, result);
                }
                viewModel.getInstalledApps(userID);
                scanUser();
            }
        });

        viewModel.launchLiveData.observe(this, launched -> {
            if (launched != null) {
                hideLoading();
                if (!launched) {
                    Context context = getContext();
                    if (context != null) {
                        Toast.makeText(context, "启动失败", Toast.LENGTH_LONG).show();
                    }
                }
            }
        });

        // 来自 Activity 结果回调的一次性安装请求：可能在本 Fragment 尚未 attach 时就已经发出，
        // 这里（attach 之后）再消费，避免直接调用 requireContext() 崩溃
        mainViewModel.getPendingInstall().observe(this, request -> {
            if (request != null && request.userId == userID) {
                mainViewModel.consumeInstall(request);
                installApk(request.source);
            }
        });

        viewBinding.stateView.showLoading();
        viewModel.getInstalledApps(userID);
    }

    @Override
    public void onStop() {
        super.onStop();
        mainViewModel.getPendingInstall().removeObservers(this);
        viewModel.appsLiveData.setValue(null);
        viewModel.appsLiveData.removeObservers(this);
        viewModel.resultLiveData.setValue(null);
        viewModel.resultLiveData.removeObservers(this);
        viewModel.launchLiveData.setValue(null);
        viewModel.launchLiveData.removeObservers(this);
    }

    @Override
    public void onDestroyView() {
        hideLoading();
        loadingDialog = null;
        super.onDestroyView();
    }

    private void unInstallApk(String packageName) {
        Context context = getContext();
        if (context == null) {
            return;
        }
        new androidx.appcompat.app.AlertDialog.Builder(context)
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
        if (!isAdded() || getContext() == null) {
            // 理论上不应走到这里（请求由 onStart 消费），保留兜底避免直接崩溃
            return;
        }
        showLoading();
        viewModel.install(source, userID);
    }

    private void scanUser() {
        if (!isAdded() || !(requireActivity() instanceof MainActivity)) {
            return;
        }
        ((MainActivity) requireActivity()).scanUser();
    }

    private void showLoading() {
        Context context = getContext();
        if (context == null) {
            return;
        }
        if (loadingDialog == null) {
            loadingDialog = LoadingUtil.createLoadingDialog(context);
        }
        LoadingUtil.showLoading(loadingDialog);
    }

    private void hideLoading() {
        LoadingUtil.hideLoading(loadingDialog);
    }
}
