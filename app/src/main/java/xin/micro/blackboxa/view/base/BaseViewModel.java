package xin.micro.blackboxa.view.base;

import androidx.lifecycle.ViewModel;

public class BaseViewModel extends ViewModel {
    protected void launchOnUI(Callback callback) {
        new Thread(() -> {
            try {
                callback.run();
            } catch (Throwable e) {
                e.printStackTrace();
            }
        }).start();
    }

    @Override
    protected void onCleared() {
        super.onCleared();
    }

    public interface Callback {
        void run() throws Exception;
    }
}
