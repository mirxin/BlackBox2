package xin.micro.blackboxa.view.main;

import android.content.Context;

import xin.micro.blackbox.BlackBoxCore;

public class BlackBoxLoadCallback {
    public void attachBaseContext(Context context) {
        context.getSharedPreferences(context.getPackageName() + "_preferences", Context.MODE_PRIVATE);
        BlackBoxCore.get().doAttachBaseContext(context);
    }

    public void addLifecycleCallback() {
    }
}
