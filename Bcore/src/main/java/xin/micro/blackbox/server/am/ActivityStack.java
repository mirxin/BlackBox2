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
import android.util.Log;

import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.LinkedList;
import java.util.List;
import java.util.Map;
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

    public static final int LAUNCH_TIME_OUT = 0;
    private final Handler mHandler = new Handler(Looper.getMainLooper()) {
        @Override
        public void handleMessage(Message msg) {
            switch (msg.what) {
                case LAUNCH_TIME_OUT:
                    ActivityRecord record = (ActivityRecord) msg.obj;
                    if (record != null) {
                        synchronized (mLaunchingActivities) {
                            mLaunchingActivities.remove(record.id);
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
    }

    public int startActivityLocked(int userId, Intent intent, String resolvedType, IBinder resultTo, String resultWho, int requestCode, int flags, Bundle options) {
        validateTaskStateLocked();

        ResolveInfo resolveInfo = BPackageManagerService.get().resolveActivity(intent, GET_ACTIVITIES, resolvedType, userId);
        if (resolveInfo == null || resolveInfo.activityInfo == null) {
            return 0;
        }
        Log.d(TAG, "startActivityLocked : " + intent.getComponent().toString());
        ActivityInfo activityInfo = resolveInfo.activityInfo;

        ActivityRecord sourceRecord = findActivityRecordByToken(userId, resultTo);
        if (sourceRecord == null) {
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

        // 如果还没有task则新启动一个task
        if (taskRecord == null || taskRecord.needNewTask()) {
            return startActivityInNewTaskLocked(userId, intent, activityInfo, resultTo, launchModeFlags);
        }
        // 移至前台
        mAms.moveTaskToFront(taskRecord.id, 0);

        boolean notStartToFront = false;
        if (clearTop || singleTop || clearTask) {
            notStartToFront = true;
        }

        boolean startTaskToFront = !notStartToFront
                && ComponentUtils.intentFilterEquals(taskRecord.rootIntent, intent)
                && taskRecord.rootIntent.getFlags() == intent.getFlags();

        if (startTaskToFront)
            return 0;

        ActivityRecord topActivityRecord = taskRecord.getTopActivityRecord();
        ActivityRecord targetActivityRecord = findActivityRecordByComponentName(userId, ComponentUtils.toComponentName(activityInfo));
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

        if (singleTop && !clearTop) {
            if (ComponentUtils.intentFilterEquals(topActivityRecord.intent, intent)) {
                newIntentRecord = topActivityRecord;
            } else {
                synchronized (mLaunchingActivities) {
                    for (ActivityRecord launchingActivity : mLaunchingActivities.values()) {
                        if (!launchingActivity.finished && launchingActivity.component.equals(intent.getComponent())) {
                            // todo update onNewIntent from intent
                            ignore = true;
                        }
                    }
                }
            }
        }

        if (activityInfo.launchMode == ActivityInfo.LAUNCH_SINGLE_TASK && !clearTop) {
            if (ComponentUtils.intentFilterEquals(topActivityRecord.intent, intent)) {
                newIntentRecord = topActivityRecord;
            } else {
                ActivityRecord record = findActivityRecordByComponentName(userId, ComponentUtils.toComponentName(activityInfo));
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
            deliverNewIntentLocked(newIntentRecord, intent);
            return 0;
        } else if (ignore) {
            return 0;
        }

        if (resultTo == null) {
            ActivityRecord top = taskRecord.getTopActivityRecord();
            if (top != null) {
                resultTo = top.token;
            }
        } else if (sourceTask != null) {
            ActivityRecord top = sourceTask.getTopActivityRecord();
            if (top != null) {
                resultTo = top.token;
            }
        }
        return startActivityInSourceTask(intent,
                resolvedType, resultTo, resultWho, requestCode, flags, options, userId, topActivityRecord, activityInfo, launchModeFlags);
    }

    private void deliverNewIntentLocked(ActivityRecord activityRecord, Intent intent) {
        try {
            activityRecord.processRecord.client.handleNewIntent(activityRecord.token, intent);
        } catch (RemoteException e) {
            e.printStackTrace();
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
        Intent shadow = startActivityProcess(userId, intent, activityInfo, record, Process.myUid());

        shadow.addFlags(Intent.FLAG_ACTIVITY_MULTIPLE_TASK);
        shadow.addFlags(Intent.FLAG_ACTIVITY_NEW_DOCUMENT);
        shadow.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        shadow.addFlags(launchMode);

        ProcessCore.getInstance().getContext().startActivity(shadow);
        return 0;
    }

    private int startActivityInSourceTask(Intent intent, String resolvedType,
                                          IBinder resultTo, String resultWho, int requestCode, int flags,
                                          Bundle options,
                                          int userId, ActivityRecord sourceRecord, ActivityInfo activityInfo, int launchMode) {
        ActivityRecord selfRecord = newActivityRecord(intent, activityInfo, resultTo, userId);
        Intent shadow = startActivityProcess(userId, intent, activityInfo, selfRecord, Process.myUid());
        shadow.setAction(UUID.randomUUID().toString());
        shadow.addFlags(launchMode);
        if (resultTo == null) {
            shadow.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        }
        return realStartActivityLocked(sourceRecord.processRecord.appThread, shadow, resolvedType, resultTo, resultWho, requestCode, flags, options);
    }

    private int realStartActivityLocked(IInterface appThread, Intent intent, String resolvedType,
                                        IBinder resultTo, String resultWho, int requestCode, int flags,
                                        Bundle options) {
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

            IActivityManager.startActivity.call(ActivityManagerNative.getDefault.call(), args);
        } catch (Throwable e) {
            e.printStackTrace();
        }
        return 0;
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
            for (ActivityRecord activity : task.activities) {
                if (activity.userId == userId) {
                    if (activity.finished) {
                        try {
                            activity.processRecord.client.finishActivity(activity.token);
                        } catch (RemoteException e) {
                            e.printStackTrace();
                        }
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
            mHandler.sendMessageDelayed(obtain, 2000);
        }
        return targetRecord;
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
                    if (activity.component.equals(componentName)) {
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
            Log.d(TAG, "onActivityCreated : " + record.component.toString());
        }
    }

    public void onActivityResumed(int userId, IBinder token) {
        synchronized (mTasks) {
            synchronizeTasks();
            ActivityRecord activityRecord = findActivityRecordByToken(userId, token);
            if (activityRecord == null) {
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

    private void synchronizeTasks() {
        List<ActivityManager.RecentTaskInfo> recentTasks = mAms.getRecentTasks(100, 0);
        Map<Integer, TaskRecord> newTasks = new LinkedHashMap<>();
        for (int i = recentTasks.size() - 1; i >= 0; i--) {
            ActivityManager.RecentTaskInfo next = recentTasks.get(i);
            TaskRecord taskRecord = mTasks.get(next.id);
            if (taskRecord == null) {
                continue;
            }
            newTasks.put(next.id, taskRecord);
        }
        mTasks.clear();
        mTasks.putAll(newTasks);
    }
}