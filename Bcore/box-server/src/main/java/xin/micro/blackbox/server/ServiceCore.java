package xin.micro.blackbox.server;

import android.content.Context;
import android.content.pm.PackageManager;

public class ServiceCore {

    private static ServiceCore INSTANCE;
    private final Context context;

    private ServiceCore(Context context) {
        this.context = context;
    }

    public static void init(Context context) {
        INSTANCE = new ServiceCore(context);
    }

    public static ServiceCore getInstance() {
        return INSTANCE;
    }

    public static PackageManager getPackageManager() {
        return INSTANCE.context.getPackageManager();
    }

    public String getHostPackageName() {
        return context.getPackageName();//xin.micro.blackbox ?
    }

    public Context getContext() {
        return this.context;
    }
}
