package xin.micro.blackbox.server.am;

import android.app.ActivityManager;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ResolveInfo;
import android.content.pm.ServiceInfo;
import android.os.Binder;
import android.os.IBinder;
import android.os.RemoteException;
import android.util.Log;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.UUID;
import java.util.concurrent.atomic.AtomicInteger;

import xin.micro.blackbox.share.StubManifest;
import xin.micro.blackbox.client.stub.record.StubServiceRecord;
import xin.micro.blackbox.entity.UnbindRecord;
import xin.micro.blackbox.entity.am.RunningServiceInfo;
import xin.micro.blackbox.server.BProcessManager;
import xin.micro.blackbox.server.IEmpty;
import xin.micro.blackbox.server.ProcessRecord;
import xin.micro.blackbox.server.pm.BPackageManagerService;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.server.ServiceCore;

/**
 * Created by Milk on 4/7/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 *
 * <p>三个表（{@link #runningServiceRecords}、{@link #runningTokens}、
 * {@link #connectedServices}）互为索引，必须同时维护，因此统一由 {@link #serviceLock} 保护。
 * 原实现只对 runningServiceRecords 加锁，{@code unbindService}、{@code onServiceDestroy}、
 * {@code getRunningServiceInfo} 以及 binder 死亡回调都是裸访问。</p>
 */
public class ActiveServices {
    public static final String TAG = "ActiveServices";

    private final Object serviceLock = new Object();
    private final Map<Intent.FilterComparison, RunningServiceRecord> runningServiceRecords = new HashMap<>();
    private final Map<IBinder, ConnectedServiceRecord> connectedServices = new HashMap<>();
    private final Map<IBinder, RunningServiceRecord> runningTokens = new HashMap<>();

    public void startService(Intent intent, String resolvedType, boolean requireForeground, int userId) {
        ResolveInfo resolveInfo = resolveService(intent, resolvedType, userId);
        if (resolveInfo == null) {
            return;
        }
        ServiceInfo serviceInfo = resolveInfo.serviceInfo;
        ProcessRecord processRecord = startProcessIfNeed(serviceInfo, userId);

        RunningServiceRecord runningServiceRecord;
        synchronized (serviceLock) {
            runningServiceRecord = getOrCreateRunningServiceRecordLocked(intent);
            runningServiceRecord.serviceInfo = serviceInfo;
            runningServiceRecord.getAndIncrementStartId();
        }

        final Intent stubServiceIntent = createStubServiceIntent(intent, serviceInfo, processRecord, runningServiceRecord);
        // startService() 会走 AMS，回调期间可能重新进入本类（onServiceDestroy 等），
        // 所以放到工作线程执行，绝不能在持有 serviceLock 时调用。
        startServiceAsync(stubServiceIntent);
    }

    private static void startServiceAsync(Intent stubServiceIntent) {
        new Thread(() -> {
            try {
                ServiceCore.getInstance().getContext().startService(stubServiceIntent);
            } catch (Throwable e) {
                Log.e(TAG, "start service error", e);
            }
        }, "bb-start-service").start();
    }

    public int stopService(Intent intent, String resolvedType, int userId) {
        RunningServiceRecord runningServiceRecord;
        synchronized (serviceLock) {
            runningServiceRecord = findRunningServiceRecordLocked(intent);
            if (runningServiceRecord == null) {
                return 0;
            }
            if (runningServiceRecord.bindCount.get() > 0) {
                Log.d(TAG, "There are also connections");
                return 0;
            }
        }

        ResolveInfo resolveInfo = resolveService(intent, resolvedType, userId);
        if (resolveInfo == null) {
            return 0;
        }
        ServiceInfo serviceInfo = resolveInfo.serviceInfo;
        ProcessRecord processRecord = BProcessManager.get().findProcessRecord(
                serviceInfo.packageName,
                serviceInfo.processName,
                userId);
        if (processRecord == null) {
            return 0;
        }
        try {
            processRecord.client.stopService(new ComponentName(serviceInfo.packageName, serviceInfo.name));
        } catch (RemoteException e) {
            Log.e(TAG, "stop service error", e);
        }
        runningServiceRecord.startId.set(0);
        return 0;
    }

    public void stopServiceToken(ComponentName className, IBinder token, int userId) {
        RunningServiceRecord runningServiceByToken;
        synchronized (serviceLock) {
            runningServiceByToken = runningTokens.get(token);
        }
        if (runningServiceByToken != null) {
            stopService(runningServiceByToken.intent, null, userId);
        }
    }

    public Intent bindService(Intent intent, final IBinder binder, String resolvedType, int userId) {
        ResolveInfo resolveInfo = resolveService(intent, resolvedType, userId);
        if (resolveInfo == null) {
            return intent;
        }
        ServiceInfo serviceInfo = resolveInfo.serviceInfo;
        ProcessRecord processRecord = startProcessIfNeed(serviceInfo, userId);

        RunningServiceRecord runningServiceRecord;
        synchronized (serviceLock) {
            runningServiceRecord = getOrCreateRunningServiceRecordLocked(intent);
            runningServiceRecord.serviceInfo = serviceInfo;

            if (binder != null) {
                ConnectedServiceRecord connectedService = connectedServices.get(binder);
                if (connectedService == null) {
                    connectedService = new ConnectedServiceRecord();
                    try {
                        binder.linkToDeath(new ServiceBinderDeathRecipient(binder), 0);
                    } catch (RemoteException e) {
                        Log.e(TAG, "linkToDeath error", e);
                    }
                    connectedService.iBinder = binder;
                    connectedService.intent = intent;
                    connectedServices.put(binder, connectedService);
                    // 只有新建立的连接才增加引用计数，重复 bind 同一 binder 不应重复计数。
                    runningServiceRecord.incrementBindCountAndGet();
                }
                runningServiceRecord.connectedServiceRecord = connectedService;
            }
        }
        return createStubServiceIntent(intent, serviceInfo, processRecord, runningServiceRecord);
    }

    public void unbindService(IBinder binder, int userId) {
        synchronized (serviceLock) {
            ConnectedServiceRecord connectedService = connectedServices.remove(binder);
            if (connectedService == null) {
                return;
            }
            RunningServiceRecord runningServiceRecord =
                    findRunningServiceRecordLocked(connectedService.intent);
            if (runningServiceRecord != null) {
                runningServiceRecord.connectedServiceRecord = null;
                runningServiceRecord.bindCount.decrementAndGet();
            }
        }
    }

    public void onStartCommand(Intent proxyIntent, int userId) {
    }

    public void onServiceDestroy(Intent proxyIntent, int userId) {
        if (proxyIntent == null) {
            return;
        }
        StubServiceRecord stubServiceRecord = StubServiceRecord.create(proxyIntent);
        if (stubServiceRecord.serviceIntent != null) {
            proxyIntent = stubServiceRecord.serviceIntent;
        }
        synchronized (serviceLock) {
            RunningServiceRecord remove = runningServiceRecords.remove(new Intent.FilterComparison(proxyIntent));
            if (remove != null) {
                runningTokens.remove(remove.asBinder());
            }
        }
    }

    public UnbindRecord onServiceUnbind(Intent proxyIntent, int userId) throws RemoteException {
        if (proxyIntent == null) {
            return null;
        }
        StubServiceRecord stubServiceRecord = StubServiceRecord.create(proxyIntent);
        ComponentName component = stubServiceRecord.serviceIntent.getComponent();

        UnbindRecord record = new UnbindRecord();
        record.setComponentName(component);
        synchronized (serviceLock) {
            RunningServiceRecord runningServiceRecord = findRunningServiceRecordLocked(stubServiceRecord.serviceIntent);
            if (runningServiceRecord == null) {
                return null;
            }
            record.setBindCount(runningServiceRecord.bindCount.get());
            record.setStartId(runningServiceRecord.startId.get());
        }
        return record;
    }

    private ProcessRecord startProcessIfNeed(ServiceInfo serviceInfo, int userId) {
        ProcessRecord processRecord = BProcessManager.get().startProcessIfNeedLocked(
                serviceInfo.packageName,
                serviceInfo.processName,
                userId,
                -1,
                Binder.getCallingUid(),
                Binder.getCallingPid());
        if (processRecord == null) {
            throw new RuntimeException("Unable to create " + serviceInfo.name);
        }
        return processRecord;
    }

    private Intent createStubServiceIntent(Intent targetIntent, ServiceInfo serviceInfo, ProcessRecord processRecord, RunningServiceRecord runningServiceRecord) {
        Intent stub = new Intent();
        ComponentName stubComp = new ComponentName(ProcessCore.getInstance().getHostPackageName(), StubManifest.getStubService(processRecord.vpid));
        stub.setComponent(stubComp);
        stub.setAction(UUID.randomUUID().toString());
        StubServiceRecord.saveStub(stub, targetIntent, serviceInfo, processRecord.userId, runningServiceRecord.startId.get());
        return stub;
    }

    private RunningServiceRecord getOrCreateRunningServiceRecordLocked(Intent intent) {
        RunningServiceRecord runningServiceRecord = findRunningServiceRecordLocked(intent);
        if (runningServiceRecord == null) {
            runningServiceRecord = new RunningServiceRecord();
            runningServiceRecord.intent = intent;
            runningServiceRecords.put(new Intent.FilterComparison(intent), runningServiceRecord);
            runningTokens.put(runningServiceRecord.asBinder(), runningServiceRecord);
        }
        return runningServiceRecord;
    }

    /** 调用方需持有 {@link #serviceLock}。 */
    private RunningServiceRecord findRunningServiceRecordLocked(Intent intent) {
        return runningServiceRecords.get(new Intent.FilterComparison(intent));
    }

    public RunningServiceInfo getRunningServiceInfo(String callerPackage, int userId) {
        ActivityManager manager = (ActivityManager) ServiceCore.getInstance().getContext()
                .getSystemService(Context.ACTIVITY_SERVICE);
        List<ActivityManager.RunningServiceInfo> runningServices = manager.getRunningServices(Integer.MAX_VALUE);
        Map<Integer, ActivityManager.RunningServiceInfo> serviceInfoMap = new HashMap<>();
        if (runningServices != null) {
            for (ActivityManager.RunningServiceInfo runningService : runningServices) {
                serviceInfoMap.put(runningService.pid, runningService);
            }
        }

        List<RunningServiceRecord> records;
        synchronized (serviceLock) {
            records = new ArrayList<>(runningServiceRecords.values());
        }

        RunningServiceInfo info = new RunningServiceInfo();
        for (RunningServiceRecord value : records) {
            ServiceInfo serviceInfo = value.serviceInfo;
            if (serviceInfo == null) {
                continue;
            }

            ProcessRecord processRecord = BProcessManager.get().findProcessRecord(
                    callerPackage,
                    serviceInfo.processName,
                    userId);
            if (processRecord == null) {
                continue;
            }

            ActivityManager.RunningServiceInfo runningServiceInfo = serviceInfoMap.get(processRecord.pid);
            if (runningServiceInfo != null) {
                runningServiceInfo.process = processRecord.processName;
                runningServiceInfo.service = new ComponentName(serviceInfo.packageName, serviceInfo.name);
                info.runningServiceInfoList.add(runningServiceInfo);
            }
        }
        return info;
    }

    public IBinder peekService(Intent intent, String resolvedType, int userId) {
        ResolveInfo resolveInfo = resolveService(intent, resolvedType, userId);
        if (resolveInfo == null) {
            return null;
        }
        ProcessRecord processRecord = BProcessManager.get().findProcessRecord(
                resolveInfo.serviceInfo.packageName,
                resolveInfo.serviceInfo.processName,
                userId);
        if (processRecord == null) {
            return null;
        }
        try {
            return processRecord.client.peekService(intent);
        } catch (RemoteException e) {
            Log.e(TAG, "peekService error", e);
        }
        return null;
    }

    private ResolveInfo resolveService(Intent intent, String resolvedType, int userId) {
        return BPackageManagerService.get().resolveService(intent, 0, resolvedType, userId);
    }

    /**
     * 客户端 binder 死亡时清掉连接记录。写成了独立类而不是匿名类：匿名内部类持有 {@code binder}
     * 的隐式引用，原实现在回调里调用 {@code binder.unlinkToDeath(this, 0)} 属于自引用，
     * 这里显式传参更清楚，也顺手补上了对 {@code serviceLock} 的加锁。
     */
    private final class ServiceBinderDeathRecipient implements IBinder.DeathRecipient {
        private final IBinder binder;

        ServiceBinderDeathRecipient(IBinder binder) {
            this.binder = binder;
        }

        @Override
        public void binderDied() {
            try {
                binder.unlinkToDeath(this, 0);
            } catch (Throwable ignored) {
            }
            synchronized (serviceLock) {
                connectedServices.remove(binder);
            }
        }
    }

    public static class RunningServiceRecord extends IEmpty.Stub {
        // onStartCommand startId
        private final AtomicInteger startId = new AtomicInteger(1);
        private final AtomicInteger bindCount = new AtomicInteger(0);
        // 正在连接的服务
        private ConnectedServiceRecord connectedServiceRecord;

        private ServiceInfo serviceInfo;
        private Intent intent;

        public int getAndIncrementStartId() {
            return startId.getAndIncrement();
        }

        public int decrementBindCountAndGet() {
            return bindCount.decrementAndGet();
        }

        public int incrementBindCountAndGet() {
            return bindCount.incrementAndGet();
        }

        @Override
        public IBinder asBinder() {
            return this;
        }
    }

    public static class ConnectedServiceRecord {
        private IBinder iBinder;
        private Intent intent;
    }
}
