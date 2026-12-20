package xin.micro.blackbox.client;

import android.content.Context;
import android.util.Log;

public final class ClientCore {
    private static final String TAG = "ClientCore";
    private static ClientCore INSTANCE;
    private final Context context;
    private final String hostPackageName;

    private ClientCore(Context context) {
        this.context = context;
        this.hostPackageName = context.getPackageName();
    }

    public static ClientCore getInstance() {
        return INSTANCE;
    }

    public static void init(Context context) {
        Log.i("[CoreApp]", "EVENT: ClientCore");
        INSTANCE = new ClientCore(context);
        VMCore.load();
        VMCore.native_fakeBuild();
        Log.i(TAG, "ClientCore init completed");
    }

    public String getHostPackageName() {
        return hostPackageName;
    }

    public Context getContext() {
        return context;
    }
}
