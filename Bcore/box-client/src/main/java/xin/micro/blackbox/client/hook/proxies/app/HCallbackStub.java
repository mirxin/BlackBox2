package xin.micro.blackbox.client.hook.proxies.app;

import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.os.Handler;
import android.os.IBinder;
import android.os.Message;
import android.os.RemoteException;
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


/**
 * Created by Milk on 3/31/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class HCallbackStub implements IInjectHook, Handler.Callback {
    public static final String TAG = "HCallbackStub";
    private Handler.Callback mOtherCallback;
    private AtomicBoolean mBeing = new AtomicBoolean(false);

    private Handler.Callback getHCallback() {
        return mirror.android.os.Handler.mCallback.get(getH());
    }

    private Handler getH() {
        Object currentActivityThread = BClient.mainThread();
        return ActivityThread.mH.get(currentActivityThread);
    }

    @Override
    public void injectHook() {
        mOtherCallback = getHCallback();
        if (mOtherCallback != null && (mOtherCallback == this || mOtherCallback.getClass().getName().equals(this.getClass().getName()))) {
            mOtherCallback = null;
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
        if (!mBeing.getAndSet(true)) {
            try {
                // Ported from VirtualBox HCallbackStub: swallow the system's SCHEDULE_CRASH
                // message so a vapp crash is not reported back to the system server.
                int scheduleCrash = scheduleCrashWhat();
                if (scheduleCrash != -1 && msg.what == scheduleCrash) {
                    Object reason = msg.obj;
                    new RemoteException(reason instanceof String ? (String) reason : String.valueOf(reason))
                            .printStackTrace();
                    return true;
                }
                if (BuildCompat.isPie()) {
                    if (msg.what == ActivityThread.H.EXECUTE_TRANSACTION.get()) {
                        if (handleLaunchActivity(msg.obj)) {
                            getH().sendMessageAtFrontOfQueue(Message.obtain(msg));
                            return true;
                        }
                        // The lifecycle binder calls (activityResumed / activityDestroyed) are not
                        // always routed through our service proxy, so report from here as well:
                        // without it the server keeps believing a closed activity is still alive
                        // and later launches silently target a dead token.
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
                if (mOtherCallback != null) {
                    return mOtherCallback.handleMessage(msg);
                }
                return false;
            } finally {
                mBeing.set(false);
            }
        }
        return false;
    }

    private static int scheduleCrashWhat() {
        try {
            return ActivityThread.H.SCHEDULE_CRASH != null ? ActivityThread.H.SCHEDULE_CRASH.get() : -1;
        } catch (Throwable e) {
            return -1;
        }
    }

    private Object getLaunchActivityItem(Object clientTransaction) {
        if (clientTransaction == null) {
            return null;
        }

        List<Object> mActivityCallbacks = ClientTransaction.mActivityCallbacks.get(clientTransaction);
        if (mActivityCallbacks == null || mActivityCallbacks.isEmpty()) {
            return null;
        }

        for (Object obj : mActivityCallbacks) {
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

    private static final String ITEM_RESUME = "android.app.servertransaction.ResumeActivityItem";
    private static final String ITEM_DESTROY = "android.app.servertransaction.DestroyActivityItem";

    /**
     * Reports resume / destroy to the server from the transaction itself. Doing it here does not
     * depend on the guest reaching the activity task manager proxy, and it runs before the state
     * actually changes, so the server never keeps a closed activity as the current top.
     */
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
        ActivityInfo activityInfo = stubRecord.mActivityInfo;
        if (activityInfo != null) {
            if (BClient.getClientConfig() == null) {
                BActivityManager.get().restartProcess(activityInfo.packageName, activityInfo.processName, stubRecord.mUserId);
                return true;
            }
            // bind
            if (!BClient.getClient().isInit()) {
                BClient.getClient().bindApplication(activityInfo.packageName,
                        activityInfo.processName);
                return true;
            }

            int taskId = IActivityManager.getTaskForActivity.call(ActivityManagerNative.getDefault.call(), token, false);
            // Ported from VirtualBox HCallbackStub: apply the target activity's requested
            // orientation, which the system only knows about for the real (stub) activity.
            if (activityInfo.screenOrientation != ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED) {
                try {
                    IActivityManager.setRequestedOrientation.call(
                            ActivityManagerNative.getDefault.call(), token, activityInfo.screenOrientation);
                } catch (Throwable e) {
                    e.printStackTrace();
                }
            }
            BActivityManager.get().onActivityCreated(taskId, token, stubRecord.mActivityRecordId);

            if (BuildCompat.isPie()) {
                LaunchActivityItem.mIntent.set(r, stubRecord.mTarget);
                LaunchActivityItem.mInfo.set(r, activityInfo);
            } else {
                ActivityThread.ActivityClientRecord.intent.set(r, stubRecord.mTarget);
                ActivityThread.ActivityClientRecord.activityInfo.set(r, activityInfo);
            }
        }
        return false;
    }
}
