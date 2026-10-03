package xin.micro.blackboxa.view.list;

import androidx.lifecycle.MutableLiveData;

import java.util.List;

import xin.micro.blackboxa.bean.AppInfo;
import xin.micro.blackboxa.data.AppsRepository;
import xin.micro.blackboxa.view.base.BaseViewModel;

public class ListViewModel extends BaseViewModel {
    private final AppsRepository repo;
    public final MutableLiveData<List<AppInfo>> appsLiveData = new MutableLiveData<>();
    public final MutableLiveData<Boolean> previewingLiveData = new MutableLiveData<>();

    public ListViewModel(AppsRepository repo) {
        this.repo = repo;
    }

    public void previewInstalledList() {
        launchOnUI(() -> repo.previewInstallList(previewingLiveData, appsLiveData));
    }

    public void getInstallAppList() {
        launchOnUI(() -> repo.getInstalledAppList(previewingLiveData, appsLiveData));
    }
}
