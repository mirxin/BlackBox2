// IVClient.aidl
package xin.micro.blackbox.client;

// Declare any non-default types here with import statements

import android.os.IBinder;
import android.content.ComponentName;
import android.content.Intent;
import java.util.List;
import android.content.pm.ResolveInfo;
import xin.micro.blackbox.entity.am.ReceiverData;

interface IBClient {
    IBinder getActivityThread();
    void bindApplication();
    void stopService(in ComponentName componentName);
    void restartJobService(String selfId);
    IBinder acquireContentProviderClient(in ProviderInfo providerInfo);

    IBinder peekService(in Intent intent);
    void finishActivity(IBinder token);
    // Returns false when no live activity exists for the token, the server then starts a
    // new instance instead of dropping the launch.
    boolean handleNewIntent(IBinder token, in Intent intent);
    void scheduleReceiver(in ReceiverData data);
}
