package xin.micro.blackbox.client;

import android.content.Context;
import android.util.Log;

public class ClientCore {
    private static final String TAG = "ClientCore";
    private static ClientCore INSTANCE;
    private final Context context;

    private ClientCore(Context context) {
        this.context = context;
    }

    public static ClientCore getInstance() {
        return INSTANCE;
    }

    public static void init(Context context) {
        Log.i("[CoreApp]", "EVENT: ClientCore");
        INSTANCE = new ClientCore(context);

        VMCore.load();// 只加载 native 库；link 注册在 native_setVpid(vpid) 时才真正开始
        VMCore.native_fakeBuild();

        Log.i(TAG, "ClientCore init completed");
    }

    public String getHostPackageName() {
        return context.getPackageName();//xin.micro.blackboxa ?
    }

    public Context getContext() {
        return context;
    }
}
