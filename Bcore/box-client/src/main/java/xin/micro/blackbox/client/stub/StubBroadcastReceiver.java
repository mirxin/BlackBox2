package xin.micro.blackbox.client.stub;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.os.RemoteException;
import android.util.Log;

import xin.micro.blackbox.client.managers.BActivityManager;
import xin.micro.blackbox.client.stub.record.StubBroadcastRecord;
import xin.micro.blackbox.entity.am.PendingResultData;

public class StubBroadcastReceiver extends BroadcastReceiver {
    public static final String TAG = "StubBroadcastReceiver";

    @Override
    public void onReceive(Context context, Intent intent) {
        intent.setExtrasClassLoader(context.getClassLoader());
        StubBroadcastRecord record = StubBroadcastRecord.create(intent);
        if (record.intent == null) {
            return;
        }
        PendingResult pendingResult = goAsync();
        try {
            BActivityManager.get()
                    .scheduleBroadcastReceiver(
                            record.intent, new PendingResultData(pendingResult), record.userId);
        } catch (RemoteException e) {
            Log.w(TAG, "scheduleBroadcastReceiver failed", e);
            pendingResult.finish();
        }
    }
}
