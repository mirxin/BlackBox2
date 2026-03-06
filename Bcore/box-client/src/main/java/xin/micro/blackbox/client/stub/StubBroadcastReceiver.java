package xin.micro.blackbox.client.stub;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.os.RemoteException;
import xin.micro.blackbox.client.frameworks.BActivityManager;
import xin.micro.blackbox.entity.am.PendingResultData;
import xin.micro.blackbox.client.stub.record.StubBroadcastRecord;

/** Created by BlackBox on 2022/2/25. */
public class StubBroadcastReceiver extends BroadcastReceiver {
  public static final String TAG = "StubBroadcastReceiver";

  @Override
  public void onReceive(Context context, Intent intent) {
    intent.setExtrasClassLoader(context.getClassLoader());
    StubBroadcastRecord record = StubBroadcastRecord.create(intent);
    if (record.mIntent == null) {
      return;
    }
    PendingResult pendingResult = goAsync();
    try {
      BActivityManager.get()
          .scheduleBroadcastReceiver(
              record.mIntent, new PendingResultData(pendingResult), record.mUserId);
    } catch (RemoteException e) {
      pendingResult.finish();
    }
  }
}
