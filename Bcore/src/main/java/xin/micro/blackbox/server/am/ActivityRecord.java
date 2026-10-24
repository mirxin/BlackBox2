package xin.micro.blackbox.server.am;

import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.os.Binder;
import android.os.IBinder;

import java.util.UUID;

import xin.micro.blackbox.server.ProcessRecord;


/**
 * Created by Milk on 4/9/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class ActivityRecord extends Binder {
    /**
     * Stable identifier carried inside the stub intent. The record instance itself must not be
     * passed back across processes: a Binder created in the server process comes back to the
     * client as a {@link android.os.BinderProxy}, so the client has to report this id instead of
     * the record object.
     */
    public final String id = UUID.randomUUID().toString();
    public TaskRecord task;
    public IBinder token;
    public IBinder resultTo;
    public ActivityInfo info;
    public ComponentName component;
    public Intent intent;
    public int userId;
    public boolean finished;
    public ProcessRecord processRecord;
    /**
     * Creation timestamp, used to expire launch bookkeeping that the client never confirmed.
     */
    public long createTime = System.currentTimeMillis();
    /**
     * Set when the client did not report the creation back within the launch timeout. The record is
     * kept so a late report still resolves, and the component is remembered as unconfirmed so the
     * next launch can use another start path instead of silently failing again.
     */
    public boolean launchTimedOut;

    public static ActivityRecord create(Intent intent, ActivityInfo info, IBinder resultTo, int userId) {
        if (info == null) {
            throw new IllegalArgumentException("ActivityInfo can not be null");
        }
        ActivityRecord record = new ActivityRecord();
        record.intent = intent;
        record.info = info;
        record.component = new ComponentName(info.packageName, info.name);
        record.resultTo = resultTo;
        record.userId = userId;
        return record;
    }

    public boolean hasValidComponent() {
        return component != null && component.getPackageName() != null && component.getClassName() != null;
    }
}
