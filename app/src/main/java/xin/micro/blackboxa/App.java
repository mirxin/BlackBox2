package xin.micro.blackboxa;

import android.app.Application;
import android.content.Context;
import android.util.Log;

import xin.micro.blackbox.BlackBoxCore;
import xin.micro.blackboxa.view.main.BlackBoxLoadCallback;

public class App extends Application {
    public static final String TAG = "BApplication";
    private static Context context;

    public static Context getInstance() {
        return context;
    }

    @Override
    public void attachBaseContext(Context base) {
        super.attachBaseContext(base);
        context = base;
        int pid = android.os.Process.myPid();
        Log.d("MicroLX", "[CoreApp] 当前进程PID: " + pid);

        try {
            BlackBoxLoadCallback callback = new BlackBoxLoadCallback();
            callback.attachBaseContext(context);
            callback.addLifecycleCallback();
        } catch (Exception e) {
            e.printStackTrace();
        }
        Log.d("MicroLX", "[CoreApp] 当前进程PIDX2: " + pid);
    }

    @Override
    public void onCreate() {
        super.onCreate();
        BlackBoxCore.get().doCreate();
    }
}
