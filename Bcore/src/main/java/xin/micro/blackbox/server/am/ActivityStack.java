package xin.micro.blackbox.server.am;

import static android.content.pm.PackageManager.GET_ACTIVITIES;

import android.app.ActivityManager;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.pm.ApplicationInfo;
import android.content.pm.ResolveInfo;
import android.content.res.Resources;
import android.content.res.TypedArray;
import android.os.Binder;
import android.os.Bundle;
import android.os.Handler;
import android.os.IBinder;
import android.os.IInterface;
import android.os.Looper;
import android.os.Message;
import android.os.Process;
import android.os.RemoteException;
import android.text.TextUtils;
import android.util.Log;

import java.util.HashMap;
import java.util.HashSet;
import java.util.Iterator;
import java.util.LinkedHashMap;
import java.util.LinkedList;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.UUID;

import mirror.android.app.ActivityManagerNative;
import mirror.android.app.IActivityManager;
import mirror.com.android.internal.R_Hide;
import xin.micro.blackbox.client.StubManifest;
import xin.micro.blackbox.client.stub.record.StubActivityRecord;
import xin.micro.blackbox.server.BProcessManager;
import xin.micro.blackbox.server.ProcessRecord;
import xin.micro.blackbox.server.pm.BPackageManagerService;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.ComponentUtils;
import xin.micro.blackbox.utils.Slog;

/**
 * Created by Milk on 4/5/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class ActivityStack {
    public static final String TAG = "ActivityStack";

    private final ActivityManager mAms;
    private final Map<Integer, TaskRecord> mTasks = new LinkedHashMap<>();
    /**
     * Records that were created but not confirmed by the client yet, keyed by
     * {@link ActivityRecord#id}. This id travels inside the stub intent so the client can report
     * the record back without passing its Binder across processes.
     */
    private final Map<String, ActivityRecord> mLaunchingActivities = new HashMap<>();
    /**
     * Components whose last launch never reported back through
     * {@link #onActivityCreated(ProcessRecord, int, IBinder, ActivityRecord)}. Repeating the very
     * same source task launch for them is pointless - the stub activity is never created - so the
     * next attempt deliberately falls back to a standalone task launch instead of doing nothing.
     */
    private final Map<ComponentName, Long> mUnconfirmedLaunches = new HashMap<>();
    /**
     * Task ids the system currently reports through {@link ActivityManager#getRecentTasks}. A
     * {@link TaskRecord} outside this snapshot may describe a task that no longer exists.
     */
    private final Set<Integer> mSystemTaskIds = new HashSet<>();
    /**
     * False when the last {@link #synchronizeTasks()} could not ask the system (permission /
     * vendor failure). {@link #mSystemTaskIds} is meaningless then.
     */
    private boolean mSystemTaskIdsValid;

    public static final int LAUNCH_TIME_OUT = 0;
    private static final long LAUNCH_TIME_OUT_DELAY = 5000L;
    private static final long LAUNCH_RECORD_MAX_AGE = 5 * 60 * 1000L;
    private static final long UNCONFIRMED_LAUNCH_MAX_AGE = 60 * 1000L;
    private final Handler mHandler = new Handler(Looper.getMainLooper()) {
        @Override
        public void handleMessage(Message msg) {
            switch (msg.what) {
                case LAUNCH_TIME_OUT:
                    ActivityRecord record = (ActivityRecord) msg.obj;
                    if (record != null) {
                        // Do not drop the record here: a cold starting client can report the
                        // creation later, and removing it would make the server believe the
                        // activity never existed while it is actually on screen.
                        record.launchTimedOut = true;
                        Log.w(TAG, "launch timed out, no onActivityCreated for " + record.component);
                        synchronized (mUnconfirmedLaunches) {
                            mUnconfirmedLaunches.put(record.component, System.currentTimeMillis());
                        }
                    }
                    break;
                default:
                    break;
            }
        }
    };

    public ActivityStack() {
        mAms = (ActivityManager) ProcessCore.getInstance().getContext().getSystemService(Context.ACTIVITY_SERVICE);
    }

    public boolean containsFlag(Intent intent, int flag) {
        return (intent.getFlags() & flag) != 0;
    }

    public int startActivitiesLocked(int userId, Intent[] intents, String[] resolvedTypes, IBinder resultTo, Bundle options) {
        if (intents == null) {
            throw new NullPointerException("intents is null");
        }
        if (resolvedTypes == null) {
            throw new NullPointerException("resolvedTypes is null");
        }
        if (intents.length != resolvedTypes.length) {
            throw new IllegalArgumentException("intents are length different than resolvedTypes");
        }
        for (int i = 0; i < intents.length; i++) {
            startActivityLocked(userId, intents[i], resolvedTypes[i], resultTo, null, -1, 0, options);
        }
        return 0;
    }

    private void validateTaskStateLocked() {
        synchronized (mTasks) {
            synchronizeTasks();
        }
        purgeStaleLaunchRecords();
    }

    /**
     * Drops launch bookkeeping that was never confirmed by the client long ago, and forgets stale
     * "unconfirmed component" hints so a component can not stay stuck in the fallback path.
     */
    private void purgeStaleLaunchRecords() {
        long now = System.currentTimeMillis();
        synchronized (mLaunchingActivities) {
            Iterator<Map.Entry<String, ActivityRecord>> iterator = mLaunchingActivities.entrySet().iterator();
            while (iterator.hasNext()) {
                ActivityRecord record = iterator.next().getValue();
                if (record.token == null && now - record.createTime > LAUNCH_RECORD_MAX_AGE) {
                    Log.w(TAG, "drop never confirmed launch record of " + record.component);
                    iterator.remove();
                }
            }
        }
        synchronized (mUnconfirmedLaunches) {
            Iterator<Map.Entry<ComponentName, Long>> iterator = mUnconfirmedLaunches.entrySet().iterator();
            while (iterator.hasNext()) {
                if (now - iterator.next().getValue() > UNCONFIRMED_LAUNCH_MAX_AGE) {
                    iterator.remove();
                }
            }
        }
    }

    private boolean isLaunchUnconfirmed(ComponentName component) {
        if (component == null) {
            return false;
        }
        synchronized (mUnconfirmedLaunches) {
            Long time = mUnconfirmedLaunches.get(component);
            if (time == null) {
                return false;
            }
            if (System.currentTimeMillis() - time > UNCONFIRMED_LAUNCH_MAX_AGE) {
                mUnconfirmedLaunches.remove(component);
                return false;
            }
            return true;
        }
    }

    public int startActivityLocked(int userId, Intent intent, String resolvedType, IBinder resultTo, String resultWho, int requestCode, int flags, Bundle options) {
        validateTaskStateLocked();

        ResolveInfo resolveInfo = BPackageManagerService.get().resolveActivity(intent, GET_ACTIVITIES, resolvedType, userId);
        if (resolveInfo == null || resolveInfo.activityInfo == null) {
            Log.w(TAG, "startActivityLocked: unable to resolve " + intent);
            return 0;
        }
        Log.d(TAG, "startActivityLocked : " + intent.getComponent().toString());
        ActivityInfo activityInfo = resolveInfo.activityInfo;
        ComponentName targetComponent = ComponentUtils.toComponentName(activityInfo);

        ActivityRecord sourceRecord = findActivityRecordByToken(userId, resultTo);
        if (sourceRecord == null) {
            if (resultTo != null) {
                Log.d(TAG, "startActivityLocked: unknown caller token, drop resultTo");
            }
            resultTo = null;
        }
        TaskRecord sourceTask = null;
        if (sourceRecord != null) {
            sourceTask = sourceRecord.task;
        }

        String taskAffinity = ComponentUtils.getTaskAffinity(activityInfo);

        int launchModeFlags = 0;
        boolean singleTop = containsFlag(intent, Intent.FLAG_ACTIVITY_SINGLE_TOP) || activityInfo.launchMode == ActivityInfo.LAUNCH_SINGLE_TOP;
        boolean newTask = containsFlag(intent, Intent.FLAG_ACTIVITY_NEW_TASK);
        boolean clearTop = containsFlag(intent, Intent.FLAG_ACTIVITY_CLEAR_TOP);
        boolean clearTask = containsFlag(intent, Intent.FLAG_ACTIVITY_CLEAR_TASK);

        TaskRecord taskRecord = null;
        switch (activityInfo.launchMode) {
            case ActivityInfo.LAUNCH_SINGLE_TOP:
            case ActivityInfo.LAUNCH_MULTIPLE:
                taskRecord = !newTask && sourceTask != null
                        ? sourceTask : findTaskRecordByTaskAffinityLocked(userId, taskAffinity);
                break;
            case ActivityInfo.LAUNCH_SINGLE_TASK:
                taskRecord = findTaskRecordByTaskAffinityLocked(userId, taskAffinity);
                if (taskRecord == null && !newTask) {
                    taskRecord = sourceTask;
                }
                break;
            case ActivityInfo.LAUNCH_SINGLE_INSTANCE:
                taskRecord = findTaskRecordByTaskAffinityLocked(userId, taskAffinity);
                break;
        }

        // 记录里的 task 可能早已不存在：访客进程被系统杀死时收不到任何 destroy 回调，或者用户
        // 在最近任务里把这个 task 划掉。继续复用这种记录会让下面的 "already in front" 判断把
        // 这次点击直接吞掉——界面毫无反应。这里直接丢弃该记录并新建 task。
        if (taskRecord != null && !isTaskStillPresentLocked(taskRecord)) {
            Log.w(TAG, "startActivityLocked: task " + taskRecord.id + " no longer exists"
                    + " (system tasks: " + mSystemTaskIds + ", reliable: " + mSystemTaskIdsValid
                    + "), discard it and start a new task");
            discardTaskLocked(taskRecord);
            if (sourceTask == taskRecord) {
                sourceTask = null;
                sourceRecord = null;
                resultTo = null;
            }
            taskRecord = null;
        }

        // 如果还没有task则新启动一个task
        if (taskRecord == null || taskRecord.needNewTask()) {
            Log.d(TAG, "startActivityLocked: no reusable task for " + targetComponent + ", start in new task");
            return startActivityInNewTaskLocked(userId, intent, activityInfo, resultTo, launchModeFlags);
        }
        // The previous launch of this component never reached onActivityCreated. Walking the same
        // source task path again would silently fail again, so use the standalone task path.
        if (isLaunchUnconfirmed(targetComponent)) {
            Log.w(TAG, "startActivityLocked: previous launch of " + targetComponent + " was not confirmed, start in new task");
            return startActivityInNewTaskLocked(userId, intent, activityInfo, resultTo, launchModeFlags);
        }
        // 移至前台
        mAms.moveTaskToFront(taskRecord.id, 0);

        ActivityRecord topActivityRecord = taskRecord.getTopActivityRecord();

        boolean notStartToFront = false;
        if (clearTop || singleTop || clearTask) {
            notStartToFront = true;
        }

        // Only a task level launch (FLAG_ACTIVITY_NEW_TASK) may be answered by just bringing the
        // task forward. A plain startActivity from inside a task must always place a new activity
        // on top, otherwise re-opening the same page after the previous instance was closed ends
        // up being swallowed here - the click would appear to do nothing.
        boolean startTaskToFront = !notStartToFront
                && newTask
                && topActivityRecord != null
                && !topActivityRecord.finished
                && topActivityRecord.token != null
                && ComponentUtils.intentFilterEquals(taskRecord.rootIntent, intent)
                && taskRecord.rootIntent.getFlags() == intent.getFlags();

        if (startTaskToFront) {
            Log.d(TAG, "startActivityLocked: task " + taskRecord.id + " already in front, skip");
            return 0;
        }

        ActivityRecord targetActivityRecord = findActivityRecordByComponentName(userId, targetComponent);
        ActivityRecord newIntentRecord = null;
        boolean ignore = false;

        if (clearTop) {
            if (targetActivityRecord != null) {
                // 目标栈上面所有activity出栈
                synchronized (targetActivityRecord.task.activities) {
                    for (int i = targetActivityRecord.task.activities.size() - 1; i >= 0; i--) {
                        ActivityRecord next = targetActivityRecord.task.activities.get(i);
                        if (next != targetActivityRecord) {
                            next.finished = true;
                            Log.d(TAG, "makerFinish: " + next.component.toString());
                        } else {
                            if (singleTop) {
                                newIntentRecord = targetActivityRecord;
                            } else {
                                // clearTop并且不是singleTop，目标也finish，重建。
                                targetActivityRecord.finished = true;
                            }
                            break;
                        }
                    }
                }
            }
        }

        if (singleTop && !clearTop && topActivityRecord != null) {
            if (ComponentUtils.intentFilterEquals(topActivityRecord.intent, intent)) {
                newIntentRecord = topActivityRecord;
            } else {
                synchronized (mLaunchingActivities) {
                    for (ActivityRecord launchingActivity : mLaunchingActivities.values()) {
                        if (launchingActivity.launchTimedOut) {
                            // A launch that was never confirmed is stale bookkeeping, not a
                            // duplicate tap; ignoring here would swallow the user's click.
                            continue;
                        }
                        if (!launchingActivity.finished && targetComponent.equals(launchingActivity.component)) {
                            // todo update onNewIntent from intent
                            Log.d(TAG, "startActivityLocked: launch of " + targetComponent + " already pending");
                            ignore = true;
                        }
                    }
                }
            }
        }

        if (activityInfo.launchMode == ActivityInfo.LAUNCH_SINGLE_TASK && !clearTop && topActivityRecord != null) {
            if (ComponentUtils.intentFilterEquals(topActivityRecord.intent, intent)) {
                newIntentRecord = topActivityRecord;
            } else {
                ActivityRecord record = findActivityRecordByComponentName(userId, targetComponent);
                if (record != null) {
                    // 需要调用目标onNewIntent
                    newIntentRecord = record;
                    // 目标栈上面所有activity出栈
                    synchronized (taskRecord.activities) {
                        for (int i = taskRecord.activities.size() - 1; i >= 0; i--) {
                            ActivityRecord next = taskRecord.activities.get(i);
                            if (next != record) {
                                next.finished = true;
                            } else {
                                break;
                            }
                        }
                    }
                }
            }
        }

        if (activityInfo.launchMode == ActivityInfo.LAUNCH_SINGLE_INSTANCE) {
            newIntentRecord = topActivityRecord;
        }

        // clearTask finish All
        if (clearTask && newTask) {
            for (ActivityRecord activity : taskRecord.activities) {
                activity.finished = true;
            }
        }

        finishAllActivity(userId);

        if (newIntentRecord != null) {
            // 通知onNewIntent
            Log.d(TAG, "startActivityLocked: deliver new intent to " + newIntentRecord.component);
            if (!newIntentRecord.finished && deliverNewIntentLocked(newIntentRecord, intent)) {
                return 0;
            }
            // The record could not take the intent (already gone, or the client never confirmed
            // it). Fall through and start a fresh instance instead of dropping the click.
            Log.w(TAG, "startActivityLocked: unable to deliver new intent to "
                    + newIntentRecord.component + ", start a new instance");
        } else if (ignore) {
            return 0;
        }

        // Never replace a caller supplied token with a stack top token: that top record can belong
        // to an activity that is already gone, and the system AMS discards a launch whose resultTo
        // points at a dead record - which looks exactly like "the click did nothing".
        if (resultTo == null) {
            ActivityRecord top = taskRecord.getTopActivityRecord();
            if (top != null && top.token != null && !top.finished) {
                resultTo = top.token;
            }
        }
        return startActivityInSourceTask(intent,
                resolvedType, resultTo, resultWho, requestCode, flags, options, userId,
                sourceRecord != null ? sourceRecord : topActivityRecord, activityInfo, launchModeFlags);
    }

    private boolean deliverNewIntentLocked(ActivityRecord activityRecord, Intent intent) {
        if (activityRecord.processRecord == null || activityRecord.token == null) {
            Log.w(TAG, "deliverNewIntentLocked: record of " + activityRecord.component + " is not ready");
            return false;
        }
        try {
            boolean delivered = activityRecord.processRecord.client.handleNewIntent(activityRecord.token, intent);
            if (!delivered) {
                // The client no longer owns that activity: it was destroyed without us being told.
                // Mark the record dead so the caller starts a new instance instead of doing nothing.
                Log.w(TAG, "deliverNewIntentLocked: " + activityRecord.component
                        + " is already gone, drop the stale record");
                activityRecord.finished = true;
                return false;
            }
            return true;
        } catch (RemoteException e) {
            Log.w(TAG, "deliverNewIntentLocked: failed for " + activityRecord.component, e);
            activityRecord.finished = true;
            return false;
        }
    }

    private Intent startActivityProcess(int userId, Intent intent, ActivityInfo info, ActivityRecord record, int callingUid) {
        StubActivityRecord stubRecord = new StubActivityRecord(userId, info, intent, record.id);
        ProcessRecord targetApp = BProcessManager.get().startProcessIfNeedLocked(info.packageName, info.processName, userId, -1, Binder.getCallingUid(), Binder.getCallingPid());
        if (targetApp == null) {
            throw new RuntimeException("Unable to create process, name:" + info.name);
        }
        return getStartStubActivityIntentInner(intent, targetApp.vpid, userId, stubRecord, info);
    }

    private int startActivityInNewTaskLocked(int userId, Intent intent, ActivityInfo activityInfo, IBinder resultTo, int launchMode) {
        ActivityRecord record = newActivityRecord(intent, activityInfo, resultTo, userId);
        try {
            Intent shadow = startActivityProcess(userId, intent, activityInfo, record, Process.myUid());

            shadow.addFlags(Intent.FLAG_ACTIVITY_MULTIPLE_TASK);
            shadow.addFlags(Intent.FLAG_ACTIVITY_NEW_DOCUMENT);
            shadow.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            shadow.addFlags(launchMode);

            ProcessCore.getInstance().getContext().startActivity(shadow);
            Log.d(TAG, "startActivityInNewTaskLocked: " + activityInfo.name);
        } catch (Throwable e) {
            discardLaunchRecord(record);
            Log.w(TAG, "startActivityInNewTaskLocked: failed to start " + activityInfo.name, e);
        }
        return 0;
    }

    private int startActivityInSourceTask(Intent intent, String resolvedType,
                                          IBinder resultTo, String resultWho, int requestCode, int flags,
                                          Bundle options,
                                          int userId, ActivityRecord sourceRecord, ActivityInfo activityInfo, int launchMode) {
        ActivityRecord selfRecord = newActivityRecord(intent, activityInfo, resultTo, userId);
        try {
            Intent shadow = startActivityProcess(userId, intent, activityInfo, selfRecord, Process.myUid());
            shadow.setAction(UUID.randomUUID().toString());
            shadow.addFlags(launchMode);
            if (resultTo == null) {
                shadow.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            }
            IInterface appThread = null;
            if (sourceRecord != null && sourceRecord.processRecord != null) {
                appThread = sourceRecord.processRecord.appThread;
            }
            if (appThread == null) {
                ActivityRecord top = getTopActivityRecord();
                if (top != null && top.processRecord != null) {
                    appThread = top.processRecord.appThread;
                }
            }
            if (appThread == null) {
                Log.w(TAG, "startActivityInSourceTask: no client app thread for " + activityInfo.name
                        + ", start in new task");
                discardLaunchRecord(selfRecord);
                return startActivityInNewTaskLocked(userId, intent, activityInfo, resultTo, launchMode);
            }
            int result = realStartActivityLocked(appThread, shadow, resolvedType, resultTo, resultWho, requestCode, flags, options);
            if (result < 0) {
                // The system refused the start (dead resultTo, stale caller, ...). Do not swallow
                // it: fall back to the standalone task path so the click still opens the page.
                Log.w(TAG, "startActivityInSourceTask: system refused " + activityInfo.name
                        + " (result=" + result + "), start in new task");
                discardLaunchRecord(selfRecord);
                return startActivityInNewTaskLocked(userId, intent, activityInfo, resultTo, launchMode);
            }
            return result;
        } catch (Throwable e) {
            Log.w(TAG, "startActivityInSourceTask: failed to start " + activityInfo.name + ", start in new task", e);
            discardLaunchRecord(selfRecord);
            return startActivityInNewTaskLocked(userId, intent, activityInfo, resultTo, launchMode);
        }
    }

    private int realStartActivityLocked(IInterface appThread, Intent intent, String resolvedType,
                                        IBinder resultTo, String resultWho, int requestCode, int flags,
                                        Bundle options) {
        int result = 0; // ActivityManager.START_SUCCESS
        try {
            flags &= ~0x00000002; // START_FLAG_DEBUG
            flags &= ~0x00000004; // START_FLAG_NATIVE_DEBUGGING
            flags &= ~0x00000008; // START_FLAG_TRACK_ALLOCATION

            Class<?>[] classes = IActivityManager.startActivity.paramList();
            Object[] args = new Object[classes.length];

            int index = 0;
            args[index++] = appThread;
            args[index++] = ProcessCore.getInstance().getHostPackageName();
            args[index++] = intent;
            args[index++] = resolvedType;
            args[index++] = resultTo;
            args[index++] = resultWho;
            args[index++] = requestCode;
            args[index++] = flags;
            args[index++] = null;
            args[index++] = options;

            Object ret = IActivityManager.startActivity.call(ActivityManagerNative.getDefault.call(), args);
            if (ret instanceof Integer) {
                result = (Integer) ret;
            }
            if (result != 0) {
                Log.w(TAG, "realStartActivityLocked: " + intent.getComponent()
                        + " finished with result " + result);
            }
        } catch (Throwable e) {
            Log.w(TAG, "realStartActivityLocked: start " + intent.getComponent() + " threw", e);
            result = -1;
        }
        return result;
    }

    private ActivityRecord getTopActivityRecord() {
        synchronized (mTasks) {
            synchronizeTasks();
        }
        List<TaskRecord> tasks = new LinkedList<>(mTasks.values());
        if (tasks.isEmpty())
            return null;
        return tasks.get(tasks.size() - 1).getTopActivityRecord();
    }

    private Intent getStartStubActivityIntentInner(Intent intent, int vpid,
                                                   int userId, StubActivityRecord target,
                                                   ActivityInfo activityInfo) {
        Intent shadow = new Intent();
        TypedArray typedArray = null;
        boolean isTranslucent = false;
        
        try {
            // 获取ApplicationInfo的Resources
            ApplicationInfo appInfo = activityInfo.applicationInfo;
            Resources resources = null;
            
            // 尝试通过PackageManager获取Resources
            if (appInfo != null) {
                try {
                    resources = ProcessCore.getInstance().getContext().getPackageManager().getResourcesForApplication(appInfo);
                } catch (Exception e) {
                    Slog.e(TAG, "Failed to get resources for " + appInfo.packageName, e);
                }
            }
            
            if (resources == null) {
                resources = ProcessCore.getInstance().getContext().getResources();
            }
            
            int themeId;
            if (activityInfo != null && activityInfo.theme != 0
                    && (activityInfo.theme & 0xFF000000) != 0xFF000000) {
                themeId = activityInfo.theme;
            } else if (appInfo != null && appInfo.theme != 0
                    && (appInfo.theme & 0xFF000000) != 0xFF000000) {
                themeId = appInfo.theme;
            } else {
                // AppCompat widgets require an AppCompat theme; the framework default
                // android.R.style.Theme is not valid for views such as AppCompatTextView.
                themeId = androidx.appcompat.R.style.Theme_AppCompat;
            }
            
            int[] styleableWindow = R_Hide.styleable.Window.get();
            typedArray = resources.newTheme().obtainStyledAttributes(themeId, styleableWindow);
            
            isTranslucent = typedArray.getBoolean(
                R_Hide.styleable.Window_windowIsTranslucent.get(), false);
            
            Slog.d(TAG, activityInfo.name + ", windowIsTranslucent: " + isTranslucent);
            
        } catch (Throwable e) {
            Slog.e(TAG, "Failed to parse theme for " + activityInfo.name, e);
        } finally {
            if (typedArray != null) {
                typedArray.recycle();
            }
        }
        
        // 统一使用 AndroidManifest 里声明过的标准代理 Activity。
        //
        // 这里曾按 windowIsTranslucent 拼接 "StubActivity$TP<vpid>" 作为透明代理，但该名字
        // 既没有对应的 Java 内部类（只有 P0..P99），也没有在清单中注册。系统 AMS 遇到未注册
        // 组件时返回 START_CLASS_NOT_FOUND 而不会抛异常（realStartActivityLocked 只丢弃返回值），
        // 于是完全静默：界面有点击反馈、startActivityLocked 也打了日志，但 Activity 永远不创建。
        // 典型受害页面：微信登录页 MobileInputUI、注册页 RegByMobileRegAIOUI。
        //
        // 宿主代理只是给系统一个"已注册组件名"占位：真正被实例化的 Activity 由 HCallbackStub 在
        // EXECUTE_TRANSACTION 阶段替换成访客自己的 target intent/ActivityInfo，窗口主题（含
        // windowIsTranslucent）取自访客的 ActivityInfo，因此不需要透明代理变体。
        String stubActivityName = StubManifest.getStubActivity(vpid);
        
        shadow.setComponent(new ComponentName(
            ProcessCore.getInstance().getHostPackageName(), 
            stubActivityName
        ));
        
        StubActivityRecord.saveStub(shadow, intent, target.mActivityInfo, target.mActivityRecordId, target.mUserId);
        return shadow;
    }

    private void finishAllActivity(int userId) {
        for (TaskRecord task : mTasks.values()) {
            synchronized (task.activities) {
                Iterator<ActivityRecord> iterator = task.activities.iterator();
                while (iterator.hasNext()) {
                    ActivityRecord activity = iterator.next();
                    if (activity.userId != userId || !activity.finished) {
                        continue;
                    }
                    // Drop it from the stack: keeping finished records around makes later launches
                    // reuse their dead tokens as resultTo, which the system AMS silently rejects.
                    iterator.remove();
                    if (activity.token == null || activity.processRecord == null) {
                        continue;
                    }
                    try {
                        activity.processRecord.client.finishActivity(activity.token);
                    } catch (RemoteException e) {
                        Log.w(TAG, "finishAllActivity: failed for " + activity.component, e);
                    }
                }
            }
        }
    }

    /**
     * Creates a detached {@link ActivityRecord} for a shortcut launch: the launcher starts the
     * shortcut's shadow intent directly, so no client AMS call creates the record first.
     */
    public ActivityRecord createActivityRecord(Intent intent, ActivityInfo info, int userId) {
        synchronized (mTasks) {
            synchronizeTasks();
        }
        return newActivityRecord(intent, info, null, userId);
    }

    ActivityRecord newActivityRecord(Intent intent, ActivityInfo info, IBinder resultTo,
                                     int userId) {
        ActivityRecord targetRecord = ActivityRecord.create(intent, info, resultTo, userId);
        synchronized (mLaunchingActivities) {
            mLaunchingActivities.put(targetRecord.id, targetRecord);
            Message obtain = Message.obtain(mHandler, LAUNCH_TIME_OUT, targetRecord);
            mHandler.sendMessageDelayed(obtain, LAUNCH_TIME_OUT_DELAY);
        }
        return targetRecord;
    }

    private void discardLaunchRecord(ActivityRecord record) {
        if (record == null) {
            return;
        }
        synchronized (mLaunchingActivities) {
            mLaunchingActivities.remove(record.id);
            mHandler.removeMessages(LAUNCH_TIME_OUT, record);
        }
    }

    /**
     * Resolves a launching record previously handed to a client through its stub intent.
     */
    ActivityRecord findLaunchingActivity(String id) {
        synchronized (mLaunchingActivities) {
            return mLaunchingActivities.get(id);
        }
    }

    private ActivityRecord findActivityRecordByComponentName(int userId, ComponentName componentName) {
        ActivityRecord record = null;
        for (TaskRecord next : mTasks.values()) {
            if (userId == next.userId) {
                for (ActivityRecord activity : next.activities) {
                    // A destroyed activity must never be reused as the target of clearTop /
                    // SINGLE_TASK, its token can not be resumed any more.
                    if (!activity.finished && activity.component.equals(componentName)) {
                        record = activity;
                        break;
                    }
                }
            }
        }
        return record;
    }

    private ActivityRecord findActivityRecordByToken(int userId, IBinder token) {
        ActivityRecord record = null;
        if (token != null) {
            for (TaskRecord next : mTasks.values()) {
                if (userId == next.userId) {
                    for (ActivityRecord activity : next.activities) {
                        if (activity.token != null && activity.token.equals(token)) {
                            record = activity;
                            break;
                        }
                    }
                }
            }
        }
        return record;
    }

    private TaskRecord findTaskRecordByTaskAffinityLocked(int userId, String taskAffinity) {
        synchronized (mTasks) {
            for (TaskRecord next : mTasks.values()) {
                if (userId == next.userId && next.taskAffinity.equals(taskAffinity))
                    return next;
            }
            return null;
        }
    }

    private TaskRecord findTaskRecordByTokenLocked(int userId, IBinder token) {
        synchronized (mTasks) {
            for (TaskRecord next : mTasks.values()) {
                if (userId == next.userId) {
                    for (ActivityRecord activity : next.activities) {
                        if (activity.token == token) {
                            return next;
                        }
                    }
                }
            }
            return null;
        }
    }

    public void onActivityCreated(ProcessRecord processRecord, int taskId, IBinder token, ActivityRecord record) {
        synchronized (mLaunchingActivities) {
            mLaunchingActivities.remove(record.id);
            mHandler.removeMessages(LAUNCH_TIME_OUT, record);
        }
        synchronized (mUnconfirmedLaunches) {
            mUnconfirmedLaunches.remove(record.component);
        }
        synchronized (mTasks) {
            synchronizeTasks();
            TaskRecord taskRecord = mTasks.get(taskId);
            if (taskRecord == null) {
                taskRecord = new TaskRecord(taskId, record.userId, ComponentUtils.getTaskAffinity(record.info));
                taskRecord.rootIntent = record.intent;
                mTasks.put(taskId, taskRecord);
            }
            record.token = token;
            record.processRecord = processRecord;
            record.task = taskRecord;
            taskRecord.addTopActivity(record);
            Log.d(TAG, "onActivityCreated : " + record.component.toString()
                    + (record.launchTimedOut ? " (late report)" : ""));
        }
    }

    public void onActivityResumed(int userId, IBinder token) {
        synchronized (mTasks) {
            synchronizeTasks();
            ActivityRecord activityRecord = findActivityRecordByToken(userId, token);
            if (activityRecord == null) {
                Log.d(TAG, "onActivityResumed: unknown token, stack is out of sync");
                return;
            }
            Log.d(TAG, "onActivityResumed : " + activityRecord.component.toString());
            activityRecord.task.removeActivity(activityRecord);
            activityRecord.task.addTopActivity(activityRecord);
        }
    }

    public void onActivityDestroyed(int userId, IBinder token) {
        synchronized (mTasks) {
            synchronizeTasks();
            ActivityRecord activityRecord = findActivityRecordByToken(userId, token);
            if (activityRecord == null) {
                Log.d(TAG, "onActivityDestroyed: unknown token, stack is out of sync");
                return;
            }
            activityRecord.finished = true;
            Log.d(TAG, "onActivityDestroyed : " + activityRecord.component.toString());
            activityRecord.task.removeActivity(activityRecord);
        }
    }

    public void onFinishActivity(int userId, IBinder token) {
        synchronized (mTasks) {
            synchronizeTasks();
            ActivityRecord activityRecord = findActivityRecordByToken(userId, token);
            if (activityRecord == null) {
                Log.d(TAG, "onFinishActivity: unknown token, stack is out of sync");
                return;
            }
            activityRecord.finished = true;
            Log.d(TAG, "onFinishActivity : " + activityRecord.component.toString());
        }
    }

    public String getPackageForToken(IBinder token, int userId) {
        ActivityRecord activityRecord = findActivityRecordByToken(userId, token);
        if (activityRecord == null) {
            return null;
        }
        if (activityRecord.info != null) {
            return activityRecord.info.packageName;
        }
        return activityRecord.component != null ? activityRecord.component.getPackageName() : null;
    }

    public ComponentName getTaskTopActivity(int taskId, int userId) {
        synchronized (mTasks) {
            TaskRecord taskRecord = mTasks.get(taskId);
            if (taskRecord == null) {
                return null;
            }
            ActivityRecord top = taskRecord.getTopActivityRecord();
            return top != null ? top.component : null;
        }
    }

    public ComponentName getTaskBaseActivity(int taskId, int userId) {
        synchronized (mTasks) {
            TaskRecord taskRecord = mTasks.get(taskId);
            if (taskRecord == null) {
                return null;
            }
            synchronized (taskRecord.activities) {
                for (ActivityRecord record : taskRecord.activities) {
                    if (!record.finished) {
                        return record.component;
                    }
                }
                if (!taskRecord.activities.isEmpty()) {
                    return taskRecord.activities.get(0).component;
                }
            }
            return null;
        }
    }

    public String getCallingPackage(IBinder token, int userId) {
        synchronized (mTasks) {
            synchronizeTasks();
            ActivityRecord activityRecordByToken = findActivityRecordByToken(userId, token);
            if (activityRecordByToken != null) {
                ActivityRecord resultTo = findActivityRecordByToken(userId, activityRecordByToken.resultTo);
                if (resultTo != null) {
                    return resultTo.info.packageName;
                }
            }
            return ProcessCore.getInstance().getHostPackageName();
        }
    }

    public ComponentName getCallingActivity(IBinder token, int userId) {
        synchronized (mTasks) {
            synchronizeTasks();
            ActivityRecord activityRecordByToken = findActivityRecordByToken(userId, token);
            if (activityRecordByToken != null) {
                ActivityRecord resultTo = findActivityRecordByToken(userId, activityRecordByToken.resultTo);
                if (resultTo != null) {
                    return resultTo.component;
                }
            }
            return new ComponentName(ProcessCore.getInstance().getHostPackageName(), "android.app.Activity");
        }
    }

    /**
     * Tells whether the task a record points at still exists in the system. {@link #mTasks} is only
     * a cache: it outlives the real task when the guest process is killed without any destroy
     * callback, or when the task is swiped away from recents. Reusing such a record makes launches
     * look like "already in front" while nothing is on screen.
     */
    private boolean isTaskStillPresentLocked(TaskRecord taskRecord) {
        if (taskRecord == null) {
            return false;
        }
        ActivityRecord top = taskRecord.getTopActivityRecord();
        if (top != null && top.processRecord != null
                && !BProcessManager.get().isProcessAlive(top.processRecord)) {
            Log.w(TAG, "isTaskStillPresentLocked: process of " + top.component + " is dead");
            return false;
        }
        if (mSystemTaskIdsValid && !mSystemTaskIds.isEmpty()) {
            return mSystemTaskIds.contains(taskRecord.id);
        }
        // The system could not be asked, or answered with an empty list (some vendors only report
        // their own tasks): trust the record while its process is still alive and it has an activity.
        return top != null;
    }

    private void discardTaskLocked(TaskRecord taskRecord) {
        if (taskRecord == null) {
            return;
        }
        synchronized (taskRecord.activities) {
            for (ActivityRecord activity : taskRecord.activities) {
                // The record is dropped together with the task: never let a later lookup resurrect
                // it as the target of a clearTop / singleTop launch.
                activity.finished = true;
            }
        }
        synchronized (mTasks) {
            mTasks.remove(taskRecord.id);
        }
        Log.w(TAG, "discardTaskLocked: task " + taskRecord.id + " dropped, "
                + taskRecord.activities.size() + " activity record(s) released");
    }

    /**
     * The client process died. The framework sends no lifecycle callback for the activities that go
     * down with their process, so their records would stay "alive" forever and the next launch would
     * believe the app is already in the foreground. Called from
     * {@link BProcessManager#onProcessDie(ProcessRecord)}.
     */
    public void onProcessDied(ProcessRecord processRecord) {
        if (processRecord == null) {
            return;
        }
        int droppedActivities = 0;
        synchronized (mTasks) {
            Iterator<Map.Entry<Integer, TaskRecord>> taskIterator = mTasks.entrySet().iterator();
            while (taskIterator.hasNext()) {
                TaskRecord task = taskIterator.next().getValue();
                synchronized (task.activities) {
                    Iterator<ActivityRecord> iterator = task.activities.iterator();
                    while (iterator.hasNext()) {
                        ActivityRecord activity = iterator.next();
                        // Identity comparison on purpose: a restarted process owns a brand new
                        // ProcessRecord, and the records of the previous instance must not be
                        // resurrected by it.
                        if (activity.processRecord != processRecord) {
                            continue;
                        }
                        Log.w(TAG, "onProcessDied: drop " + activity.component
                                + " of dead process " + processRecord.processName);
                        activity.finished = true;
                        iterator.remove();
                        droppedActivities++;
                    }
                }
                if (task.getTopActivityRecord() == null) {
                    Log.w(TAG, "onProcessDied: drop empty task " + task.id);
                    taskIterator.remove();
                }
            }
        }
        int droppedLaunches = 0;
        synchronized (mLaunchingActivities) {
            for (ActivityRecord record : mLaunchingActivities.values()) {
                if (!belongsTo(record, processRecord)) {
                    continue;
                }
                // Keep the record: the framework may still restore the task later and the client
                // then reports it back with this id. Only make sure it can not swallow a launch in
                // the meantime (see the singleTop handling above).
                if (!record.launchTimedOut) {
                    record.launchTimedOut = true;
                    droppedLaunches++;
                }
            }
        }
        Log.d(TAG, "onProcessDied: " + processRecord.processName + ", activities=" + droppedActivities
                + ", pendingLaunches=" + droppedLaunches);
    }

    private boolean belongsTo(ActivityRecord record, ProcessRecord processRecord) {
        if (record.processRecord == processRecord) {
            return true;
        }
        // A launch that was never confirmed has neither a token nor a process record yet: match it
        // by the component it was created for.
        return record.processRecord == null
                && record.token == null
                && record.userId == processRecord.userId
                && record.info != null
                && processRecord.info != null
                && TextUtils.equals(record.info.packageName, processRecord.info.packageName)
                && TextUtils.equals(record.info.processName, processRecord.processName);
    }

    private void synchronizeTasks() {
        List<ActivityManager.RecentTaskInfo> recentTasks;
        try {
            recentTasks = mAms.getRecentTasks(100, 0);
        } catch (Throwable e) {
            // Never let a (permission / vendor) failure of getRecentTasks wipe the whole stack.
            Log.w(TAG, "synchronizeTasks: getRecentTasks failed, keep current tasks", e);
            mSystemTaskIdsValid = false;
            return;
        }
        if (recentTasks == null) {
            mSystemTaskIdsValid = false;
            return;
        }
        Set<Integer> systemTaskIds = new HashSet<>();
        Map<Integer, TaskRecord> aliveTasks = new LinkedHashMap<>();
        for (int i = recentTasks.size() - 1; i >= 0; i--) {
            ActivityManager.RecentTaskInfo next = recentTasks.get(i);
            systemTaskIds.add(next.id);
            TaskRecord taskRecord = mTasks.get(next.id);
            if (taskRecord == null) {
                continue;
            }
            aliveTasks.put(next.id, taskRecord);
        }
        // A task the system stopped listing must not be dropped while it still holds an activity
        // that was never reported as destroyed: losing it also loses the caller token, and the
        // following launches then silently take the wrong path. It is only trusted as long as the
        // process behind its top activity is still alive, though - a record of a dead process keeps
        // reporting "task already in front" while nothing is on screen.
        for (Map.Entry<Integer, TaskRecord> entry : mTasks.entrySet()) {
            if (aliveTasks.containsKey(entry.getKey())) {
                continue;
            }
            ActivityRecord top = entry.getValue().getTopActivityRecord();
            if (top == null) {
                continue;
            }
            if (top.processRecord != null && !BProcessManager.get().isProcessAlive(top.processRecord)) {
                Log.d(TAG, "synchronizeTasks: drop task " + entry.getKey() + ", its process is dead");
                continue;
            }
            Log.d(TAG, "synchronizeTasks: keep task " + entry.getKey() + " with live activities");
            aliveTasks.put(entry.getKey(), entry.getValue());
        }
        if (aliveTasks.size() != mTasks.size()) {
            Log.d(TAG, "synchronizeTasks: " + mTasks.keySet() + " -> " + aliveTasks.keySet());
        }
        if (!systemTaskIds.equals(mSystemTaskIds)) {
            Log.d(TAG, "synchronizeTasks: system tasks " + mSystemTaskIds + " -> " + systemTaskIds);
        }
        mTasks.clear();
        mTasks.putAll(aliveTasks);
        mSystemTaskIds.clear();
        mSystemTaskIds.addAll(systemTaskIds);
        mSystemTaskIdsValid = true;
    }
}