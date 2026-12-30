/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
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
