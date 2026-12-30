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
package xin.micro.blackbox.client.hook.proxies.app;

import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.os.Handler;
import android.os.IBinder;
import android.os.Message;
import android.util.Log;

import androidx.annotation.NonNull;

import java.util.List;
import java.util.concurrent.atomic.AtomicBoolean;

import mirror.android.app.ActivityManagerNative;
import mirror.android.app.ActivityThread;
import mirror.android.app.IActivityManager;
import mirror.android.app.servertransaction.ClientTransaction;
import mirror.android.app.servertransaction.LaunchActivityItem;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.IInjectHook;
import xin.micro.blackbox.client.managers.BActivityManager;
import xin.micro.blackbox.client.stub.record.StubActivityRecord;
import xin.micro.blackbox.utils.compat.BuildCompat;

public class HCallbackStub implements IInjectHook, Handler.Callback {
    public static final String TAG = "HCallbackStub";
    private static final String ITEM_RESUME = "android.app.servertransaction.ResumeActivityItem";
    private static final String ITEM_DESTROY = "android.app.servertransaction.DestroyActivityItem";
    private Handler.Callback otherCallback;
    private AtomicBoolean being = new AtomicBoolean(false);

    private static int scheduleCrashWhat() {
        try {
            return ActivityThread.H.SCHEDULE_CRASH != null ? ActivityThread.H.SCHEDULE_CRASH.get() : -1;
        } catch (Throwable e) {
            return -1;
        }
    }

    private Handler.Callback getHCallback() {
        return mirror.android.os.Handler.mCallback.get(getH());
    }

    private Handler getH() {
        Object currentActivityThread = BClient.mainThread();
        return ActivityThread.mH.get(currentActivityThread);
    }

    @Override
    public void injectHook() {
        otherCallback = getHCallback();
        if (otherCallback != null && (otherCallback == this || otherCallback.getClass().getName().equals(this.getClass().getName()))) {
            otherCallback = null;
        }
        mirror.android.os.Handler.mCallback.set(getH(), this);
    }

    @Override
    public boolean isBadEnv() {
        Handler.Callback hCallback = getHCallback();
        return hCallback != null && hCallback != this;
    }

    @Override
    public boolean handleMessage(@NonNull Message msg) {
        if (!being.getAndSet(true)) {
            try {
                // Swallow SCHEDULE_CRASH so a vapp crash is not reported to the system server.
                int scheduleCrash = scheduleCrashWhat();
                if (scheduleCrash != -1 && msg.what == scheduleCrash) {
                    Log.w(TAG, "SCHEDULE_CRASH: " + msg.obj);
                    return true;
                }
                if (BuildCompat.isPie()) {
                    if (msg.what == ActivityThread.H.EXECUTE_TRANSACTION.get()) {
                        if (handleLaunchActivity(msg.obj)) {
                            getH().sendMessageAtFrontOfQueue(Message.obtain(msg));
                            return true;
                        }
                        // Lifecycle binders do not always route through our proxy; report here too
                        // or the server keeps a closed activity alive.
                        reportLifecycle(msg.obj);
                    }
                } else {
                    if (msg.what == ActivityThread.H.LAUNCH_ACTIVITY.get()) {
                        if (handleLaunchActivity(msg.obj)) {
                            getH().sendMessageAtFrontOfQueue(Message.obtain(msg));
                            return true;
                        }
                    }
                }
                if (otherCallback != null) {
                    return otherCallback.handleMessage(msg);
                }
                return false;
            } finally {
                being.set(false);
            }
        }
        return false;
    }

    private Object getLaunchActivityItem(Object clientTransaction) {
        if (clientTransaction == null) {
            return null;
        }

        List<Object> activityCallbacks = ClientTransaction.mActivityCallbacks.get(clientTransaction);
        if (activityCallbacks == null || activityCallbacks.isEmpty()) {
            return null;
        }

        for (Object obj : activityCallbacks) {
            if (obj == null) {
                continue;
            }
            if (LaunchActivityItem.TYPE != null
                    && LaunchActivityItem.TYPE.getName().equals(obj.getClass().getCanonicalName())) {
                return obj;
            }
        }
        return null;
    }

    private void reportLifecycle(Object clientTransaction) {
        if (clientTransaction == null) {
            return;
        }
        try {
            IBinder token = ClientTransaction.mActivityToken.get(clientTransaction);
            if (token == null) {
                return;
            }
            List<Object> callbacks = ClientTransaction.mActivityCallbacks.get(clientTransaction);
            if (callbacks == null || callbacks.isEmpty()) {
                return;
            }
            boolean resumed = false;
            boolean destroyed = false;
            for (Object item : callbacks) {
                if (item == null) {
                    continue;
                }
                String name = item.getClass().getName();
                if (ITEM_RESUME.equals(name)) {
                    resumed = true;
                } else if (ITEM_DESTROY.equals(name)) {
                    destroyed = true;
                }
            }
            if (resumed) {
                BActivityManager.get().onActivityResumed(token);
            }
            if (destroyed) {
                BActivityManager.get().onActivityDestroyed(token);
            }
        } catch (Throwable e) {
            Log.w(TAG, "reportLifecycle failed", e);
        }
    }

    private boolean handleLaunchActivity(Object client) {
        Object r;
        if (BuildCompat.isPie()) {
            // ClientTransaction
            r = getLaunchActivityItem(client);
        } else {
            // ActivityClientRecord
            r = client;
        }
        if (r == null)
            return false;

        Intent intent;
        IBinder token;
        if (BuildCompat.isPie()) {
            intent = LaunchActivityItem.mIntent.get(r);
            token = ClientTransaction.mActivityToken.get(client);
        } else {
            intent = ActivityThread.ActivityClientRecord.intent.get(r);
            token = ActivityThread.ActivityClientRecord.token.get(r);
        }

        if (intent == null)
            return false;

        StubActivityRecord stubRecord = StubActivityRecord.create(intent);
        ActivityInfo activityInfo = stubRecord.activityInfo;
        if (activityInfo != null) {
            if (BClient.getClientConfig() == null) {
                BActivityManager.get().restartProcess(activityInfo.packageName, activityInfo.processName, stubRecord.userId);
                return true;
            }
            // bind
            if (!BClient.getClient().isInit()) {
                BClient.getClient().bindApplication(activityInfo.packageName,
                        activityInfo.processName);
                return true;
            }

            int taskId = IActivityManager.getTaskForActivity.call(ActivityManagerNative.getDefault.call(), token, false);
            // Apply the target activity's requested orientation (system only knows the stub's).
            if (activityInfo.screenOrientation != ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED) {
                try {
                    IActivityManager.setRequestedOrientation.call(
                            ActivityManagerNative.getDefault.call(), token, activityInfo.screenOrientation);
                } catch (Throwable e) {
                    Log.w(TAG, "setRequestedOrientation failed", e);
                }
            }
            BActivityManager.get().onActivityCreated(taskId, token, stubRecord.activityRecordId);

            if (BuildCompat.isPie()) {
                LaunchActivityItem.mIntent.set(r, stubRecord.target);
                LaunchActivityItem.mInfo.set(r, activityInfo);
            } else {
                ActivityThread.ActivityClientRecord.intent.set(r, stubRecord.target);
                ActivityThread.ActivityClientRecord.activityInfo.set(r, activityInfo);
            }
        }
        return false;
    }
}
