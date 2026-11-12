package xin.micro.blackboxa.view.apps;

import androidx.lifecycle.MutableLiveData;

import java.util.List;

import xin.micro.blackboxa.bean.AppInfo;
import xin.micro.blackboxa.data.AppsRepository;
import xin.micro.blackboxa.view.base.BaseViewModel;

public class AppsViewModel extends BaseViewModel {
    private final AppsRepository repo;
    public final MutableLiveData<List<AppInfo>> appsLiveData = new MutableLiveData<>();
    public final MutableLiveData<String> resultLiveData = new MutableLiveData<>();
    public final MutableLiveData<Boolean> launchLiveData = new MutableLiveData<>();

    public AppsViewModel(AppsRepository repo) {
        this.repo = repo;
    }

    public void getInstalledApps(int userId) {
        launchOnUi(() -> repo.getVmInstallList(userId, appsLiveData));
    }

    public void install(String source, int userId) {
        launchOnUi(() -> repo.installApk(source, userId, resultLiveData));
    }

    public void unInstall(String packageName, int userId) {
        launchOnUi(() -> repo.unInstall(packageName, userId, resultLiveData));
    }

    public void launchApk(String packageName, int userId) {
        launchOnUi(() -> repo.launchApk(packageName, userId, launchLiveData));
    }
}
