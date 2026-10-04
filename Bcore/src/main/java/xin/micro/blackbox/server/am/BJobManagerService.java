package xin.micro.blackbox.server.am;

import android.app.job.JobInfo;
import android.app.job.JobScheduler;
import android.app.job.JobWorkItem;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.content.pm.ServiceInfo;
import android.os.Binder;
import android.os.Build;
import android.os.RemoteException;
import android.text.TextUtils;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

import xin.micro.blackbox.client.StubManifest;
import xin.micro.blackbox.entity.JobRecord;
import xin.micro.blackbox.server.BProcessManager;
import xin.micro.blackbox.server.ISystemService;
import xin.micro.blackbox.server.ProcessRecord;
import xin.micro.blackbox.server.pm.BPackageManagerService;
import xin.micro.blackbox.share.process.ProcessCore;

/**
 * Created by Milk on 4/2/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class BJobManagerService extends IBJobManagerService.Stub implements ISystemService {
    private static BJobManagerService sService = new BJobManagerService();

    // process_jobId
    private Map<String, JobRecord> mJobRecords = new HashMap<>();
    // Original (vapp) service component, since the stored JobInfo's service is
    // rewritten to the host stub before being handed to the system AMS.
    private Map<String, ComponentName> mOriginalServices = new HashMap<>();

    public static BJobManagerService get() {
        return sService;
    }

    @Override
    public JobInfo schedule(JobInfo info, int userId) throws RemoteException {
        if (info == null) {
            return null;
        }
        ComponentName componentName = info.getService();
        if (componentName == null) {
            return null;
        }
        Intent intent = new Intent();
        intent.setComponent(componentName);
        ResolveInfo resolveInfo = BPackageManagerService.get().resolveService(intent, PackageManager.GET_META_DATA, null, userId);
        if (resolveInfo == null || resolveInfo.serviceInfo == null) {
            return info;
        }
        ServiceInfo serviceInfo = resolveInfo.serviceInfo;
        ProcessRecord processRecord = BProcessManager.get().findProcessRecord(serviceInfo.packageName, serviceInfo.processName, userId);
        if (processRecord == null) {
            processRecord = BProcessManager.get().
                    startProcessIfNeedLocked(serviceInfo.packageName, serviceInfo.processName, userId, -1, Binder.getCallingUid(), Binder.getCallingPid());
            if (processRecord == null) {
                throw new RuntimeException(
                        "Unable to create Process " + serviceInfo.processName);
            }
        }
        return scheduleJob(processRecord, info, serviceInfo);
    }

    @Override
    public JobRecord queryJobRecord(String processName, int jobId, int userId) throws RemoteException {
        return mJobRecords.get(formatKey(processName, jobId));
    }

    public JobInfo scheduleJob(ProcessRecord processRecord, JobInfo info, ServiceInfo serviceInfo) {
        JobRecord jobRecord = new JobRecord();
        jobRecord.mJobInfo = info;
        jobRecord.mServiceInfo = serviceInfo;

        String key = formatKey(processRecord.processName, info.getId());
        mOriginalServices.put(key, info.getService());
        mJobRecords.put(key, jobRecord);
        mirror.android.app.job.JobInfo.service.set(info, new ComponentName(ProcessCore.getInstance().getHostPackageName(), StubManifest.getStubJobService(processRecord.vpid)));
        return info;
    }

    @Override
    public JobInfo getPendingJob(String processName, int jobId, int userId) throws RemoteException {
        String key = formatKey(processName, jobId);
        return withOriginalService(key, mJobRecords.get(key));
    }

    @Override
    public List<JobInfo> getAllPendingJobs(String processName, int userId) throws RemoteException {
        List<JobInfo> jobs = new ArrayList<>();
        if (TextUtils.isEmpty(processName)) {
            return jobs;
        }
        for (Map.Entry<String, JobRecord> entry : mJobRecords.entrySet()) {
            if (entry.getKey().startsWith(processName + "_")) {
                JobInfo info = withOriginalService(entry.getKey(), entry.getValue());
                if (info != null) {
                    jobs.add(info);
                }
            }
        }
        return jobs;
    }

    @Override
    public int enqueue(JobInfo info, JobWorkItem workItem, int userId) throws RemoteException {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O || info == null || workItem == null) {
            return -1;
        }
        ComponentName componentName = info.getService();
        if (componentName == null) {
            return -1;
        }
        Intent intent = new Intent();
        intent.setComponent(componentName);
        ResolveInfo resolveInfo = BPackageManagerService.get()
                .resolveService(intent, PackageManager.GET_META_DATA, null, userId);
        if (resolveInfo == null || resolveInfo.serviceInfo == null) {
            return -1;
        }
        ServiceInfo serviceInfo = resolveInfo.serviceInfo;
        ProcessRecord processRecord = BProcessManager.get()
                .findProcessRecord(serviceInfo.packageName, serviceInfo.processName, userId);
        if (processRecord == null) {
            processRecord = BProcessManager.get().startProcessIfNeedLocked(
                    serviceInfo.packageName, serviceInfo.processName, userId, -1,
                    Binder.getCallingUid(), Binder.getCallingPid());
            if (processRecord == null) {
                return -1;
            }
        }
        JobRecord jobRecord = new JobRecord();
        jobRecord.mJobInfo = info;
        jobRecord.mServiceInfo = serviceInfo;
        String key = formatKey(processRecord.processName, info.getId());
        mOriginalServices.put(key, componentName);
        mJobRecords.put(key, jobRecord);

        mirror.android.app.job.JobInfo.service.set(info, new ComponentName(
                ProcessCore.getInstance().getHostPackageName(),
                StubManifest.getStubJobService(processRecord.vpid)));
        JobScheduler scheduler = (JobScheduler) ProcessCore.getInstance().getContext()
                .getSystemService(Context.JOB_SCHEDULER_SERVICE);
        if (scheduler == null) {
            return -1;
        }
        return scheduler.enqueue(info, workItem);
    }

    private JobInfo withOriginalService(String key, JobRecord record) {
        if (record == null || record.mJobInfo == null) {
            return null;
        }
        ComponentName original = mOriginalServices.get(key);
        if (original != null) {
            mirror.android.app.job.JobInfo.service.set(record.mJobInfo, original);
        }
        return record.mJobInfo;
    }

    @Override
    public void cancelAll(String processName, int userId) throws RemoteException {
        if (TextUtils.isEmpty(processName)) return;
        for (String key : mJobRecords.keySet()) {
            if (key.startsWith(processName + "_")) {
                JobRecord jobRecord = mJobRecords.get(key);
                // todo
            }
        }
    }

    @Override
    public int cancel(String processName, int jobId, int userId) throws RemoteException {
        return jobId;
    }

    private String formatKey(String processName, int jobId) {
        return processName + "_" + jobId;
    }

    @Override
    public void systemReady() {

    }
}
