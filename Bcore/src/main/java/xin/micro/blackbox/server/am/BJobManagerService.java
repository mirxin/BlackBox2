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
import android.util.Log;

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
    private static final BJobManagerService sService = new BJobManagerService();

    // process_jobId
    private final Map<String, JobRecord> mJobRecords = new HashMap<>();
    // Original (vapp) service component, since the stored JobInfo's service is
    // rewritten to the host stub before being handed to the system AMS.
    private final Map<String, ComponentName> mOriginalServices = new HashMap<>();

    public static BJobManagerService get() {
        return sService;
    }

    @Override
    public JobInfo schedule(JobInfo info, int userId) throws RemoteException {
        if (info == null) {
            Log.i("BJobManagerService", "schedule: null jobInfo, userId=" + userId);
            return null;
        }
        ComponentName componentName = info.getService();
        if (componentName == null) {
            Log.i("BJobManagerService", "schedule: null service in jobId=" + info.getId() + ", userId=" + userId);
            return null;
        }
        Intent intent = new Intent();
        intent.setComponent(componentName);
        ResolveInfo resolveInfo = BPackageManagerService.get().resolveService(intent, PackageManager.GET_META_DATA, null, userId);
        if (resolveInfo == null || resolveInfo.serviceInfo == null) {
            Log.i("BJobManagerService", "schedule: service not found for " + componentName + ", userId=" + userId);
            return info;
        }
        ServiceInfo serviceInfo = resolveInfo.serviceInfo;
        ProcessRecord processRecord = ensureProcessRecord(serviceInfo, userId);
        JobInfo scheduled = scheduleJob(processRecord, info, serviceInfo);
        Log.i("BJobManagerService", "schedule: processName=" + processRecord.processName
                + ", jobId=" + info.getId() + ", scheduled=" + (scheduled != null));
        return scheduled;
    }

    private ProcessRecord ensureProcessRecord(ServiceInfo serviceInfo, int userId) {
        ProcessRecord processRecord = BProcessManager.get().findProcessRecord(serviceInfo.packageName, serviceInfo.processName, userId);
        if (processRecord != null) {
            return processRecord;
        }
        processRecord = BProcessManager.get().startProcessIfNeedLocked(
                serviceInfo.packageName,
                serviceInfo.processName,
                userId,
                -1,
                Binder.getCallingUid(),
                Binder.getCallingPid());
        if (processRecord == null) {
            throw new RuntimeException("Unable to create Process " + serviceInfo.processName);
        }
        return processRecord;
    }

    @Override
    public JobRecord queryJobRecord(String processName, int jobId, int userId) throws RemoteException {
        return mJobRecords.get(formatKey(processName, jobId));
    }

    public JobInfo scheduleJob(ProcessRecord processRecord, JobInfo info, ServiceInfo serviceInfo) {
        if (info == null) {
            return null;
        }
        JobRecord jobRecord = new JobRecord();
        jobRecord.mJobInfo = info;
        jobRecord.mServiceInfo = serviceInfo;

        String key = formatKey(processRecord.processName, info.getId());
        mOriginalServices.put(key, info.getService());
        mJobRecords.put(key, jobRecord);
        ComponentName stubService = new ComponentName(
                ProcessCore.getInstance().getHostPackageName(),
                StubManifest.getStubJobService(processRecord.vpid));
        mirror.android.app.job.JobInfo.service.set(info, stubService);

        JobScheduler scheduler = (JobScheduler) ProcessCore.getInstance().getContext()
                .getSystemService(Context.JOB_SCHEDULER_SERVICE);
        if (scheduler == null) {
            Log.i("BJobManagerService", "scheduleJob: job scheduler is null for " + stubService);
            return null;
        }
        int result = scheduler.schedule(info);
        Log.i("BJobManagerService", "scheduleJob: jobId=" + info.getId() + ", result=" + result
                + ", stubService=" + stubService);
        if (result == JobScheduler.RESULT_FAILURE) {
            mJobRecords.remove(key);
            mOriginalServices.remove(key);
            return null;
        }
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
        ProcessRecord processRecord = ensureProcessRecord(serviceInfo, userId);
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
        Log.i("BJobManagerService", "cancelAll: processName=" + processName + ", userId=" + userId);
        JobScheduler scheduler = (JobScheduler) ProcessCore.getInstance().getContext()
                .getSystemService(Context.JOB_SCHEDULER_SERVICE);
        List<String> keysToRemove = new ArrayList<>();
        for (String key : mJobRecords.keySet()) {
            if (key.startsWith(processName + "_")) {
                JobRecord jobRecord = mJobRecords.get(key);
                if (jobRecord != null && jobRecord.mJobInfo != null) {
                    Log.i("BJobManagerService", "cancelAll: cancel jobId=" + jobRecord.mJobInfo.getId()
                            + ", key=" + key);
                    if (scheduler != null) {
                        scheduler.cancel(jobRecord.mJobInfo.getId());
                    }
                }
                keysToRemove.add(key);
            }
        }
        for (String key : keysToRemove) {
            mJobRecords.remove(key);
            mOriginalServices.remove(key);
        }
    }

    @Override
    public int cancel(String processName, int jobId, int userId) throws RemoteException {
        if (TextUtils.isEmpty(processName)) {
            return jobId;
        }
        Log.i("BJobManagerService", "cancel: processName=" + processName + ", jobId=" + jobId
                + ", userId=" + userId);
        String key = formatKey(processName, jobId);
        JobRecord jobRecord = mJobRecords.remove(key);
        if (jobRecord != null) {
            mOriginalServices.remove(key);
            JobScheduler scheduler = (JobScheduler) ProcessCore.getInstance().getContext()
                    .getSystemService(Context.JOB_SCHEDULER_SERVICE);
            if (scheduler != null && jobRecord.mJobInfo != null) {
                Log.i("BJobManagerService", "cancel: cancel jobId=" + jobRecord.mJobInfo.getId());
                scheduler.cancel(jobRecord.mJobInfo.getId());
            }
        }
        return jobId;
    }

    private String formatKey(String processName, int jobId) {
        return processName + "_" + jobId;
    }

    @Override
    public void systemReady() {

    }
}
