package xin.micro.blackbox.client.stub;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.os.RemoteException;

import xin.micro.blackbox.client.managers.BActivityManager;
import xin.micro.blackbox.client.stub.record.StubBroadcastRecord;
import xin.micro.blackbox.entity.am.PendingResultData;

/**
 * Created by BlackBox on 2022/2/25.
 */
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
            pendingResult.finish();
        }
    }
}
