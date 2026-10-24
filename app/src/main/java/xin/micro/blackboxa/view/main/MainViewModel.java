package xin.micro.blackboxa.view.main;

import androidx.annotation.Nullable;
import androidx.lifecycle.LiveData;
import androidx.lifecycle.MutableLiveData;
import androidx.lifecycle.ViewModel;

/**
 * Activity 作用域的 ViewModel，用于在 Activity 与（可能被 ViewPager2 回收/重建的）Fragment
 * 之间传递一次性安装请求，避免直接持有并调用未 attach 的 Fragment 实例。
 */
public class MainViewModel extends ViewModel {

    private final MutableLiveData<InstallRequest> pendingInstall = new MutableLiveData<>();

    public LiveData<InstallRequest> getPendingInstall() {
        return pendingInstall;
    }

    public void requestInstall(int userId, String source) {
        pendingInstall.setValue(new InstallRequest(userId, source));
    }

    /**
     * 消费请求：只有当前值仍是该请求时才清空，避免覆盖更新的一次性请求。
     */
    public void consumeInstall(@Nullable InstallRequest request) {
        if (request != null && pendingInstall.getValue() == request) {
            pendingInstall.setValue(null);
        }
    }

    public static class InstallRequest {
        public final int userId;
        public final String source;

        InstallRequest(int userId, String source) {
            this.userId = userId;
            this.source = source;
        }
    }
}
