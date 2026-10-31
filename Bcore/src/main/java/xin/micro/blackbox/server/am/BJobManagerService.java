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
import java.util.Iterator;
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
 *
 * <p>记录表有两个索引（{@link #mJobRecords} 与 {@link #mOriginalServices}），必须一起增删，
 * 所以共用一把 {@link #mJobLock}；原实现两个 HashMap 都是裸访问，Binder 线程并发时会得到
 * "有 JobRecord 但查不到原始 Service" 的半更新状态。{@code schedule}/{@code enqueue} 里
 * "解析 ServiceInfo → 拉起进程 → 改写成宿主 stub → 交给 JobScheduler" 的模板也收敛到了
 * {@link #scheduleInternal(JobInfo, ServiceInfo, ProcessRecord)} / {@link #resolveServiceInfo(JobInfo, int)}。</p>
 */
public class BJobManagerService extends IBJobManagerService.Stub implements ISystemService {
    private static final String TAG = "BJobManagerService";

    private static final BJobManagerService sService = new BJobManagerService();

    private final Object mJobLock = new Object();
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
            Log.i(TAG, "schedule: null jobInfo, userId=" + userId);
            return null;
        }
        ComponentName componentName = info.getService();
        if (componentName == null) {
            Log.i(TAG, "schedule: null service in jobId=" + info.getId() + ", userId=" + userId);
            return null;
        }
        ServiceInfo serviceInfo = resolveServiceInfo(info, userId);
        if (serviceInfo == null) {
            Log.i(TAG, "schedule: service not found for " + componentName + ", userId=" + userId);
            return info;
        }
        ProcessRecord processRecord = ensureProcessRecord(serviceInfo, userId);
        JobInfo scheduled = scheduleInternal(info, serviceInfo, processRecord);
        Log.i(TAG, "schedule: processName=" + processRecord.processName
                + ", jobId=" + info.getId() + ", scheduled=" + (scheduled != null));
        return scheduled;
    }

    /**
     * 解析 JobInfo 里声明的服务；服务不存在时返回 null。
     */
    private ServiceInfo resolveServiceInfo(JobInfo info, int userId) {
        Intent intent = new Intent();
        intent.setComponent(info.getService());
        ResolveInfo resolveInfo = BPackageManagerService.get()
                .resolveService(intent, PackageManager.GET_META_DATA, null, userId);
        if (resolveInfo == null || resolveInfo.serviceInfo == null) {
            return null;
        }
        return resolveInfo.serviceInfo;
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
        synchronized (mJobLock) {
            return mJobRecords.get(formatKey(processName, jobId));
        }
    }

    public JobInfo scheduleJob(ProcessRecord processRecord, JobInfo info, ServiceInfo serviceInfo) {
        return scheduleInternal(info, serviceInfo, processRecord);
    }

    /**
     * 登记记录、把 JobInfo 的 service 改写成宿主 stub 并交给系统 JobScheduler。
     *
     * @return 调度成功时返回（已被改写的）{@code info}，失败返回 null
     */
    private JobInfo scheduleInternal(JobInfo info, ServiceInfo serviceInfo, ProcessRecord processRecord) {
        if (info == null) {
            return null;
        }
        JobRecord jobRecord = new JobRecord();
        jobRecord.mJobInfo = info;
        jobRecord.mServiceInfo = serviceInfo;

        String key = formatKey(processRecord.processName, info.getId());
        ComponentName stubService = toStubService(processRecord);
        synchronized (mJobLock) {
            mOriginalServices.put(key, info.getService());
            mJobRecords.put(key, jobRecord);
        }
        mirror.android.app.job.JobInfo.service.set(info, stubService);

        JobScheduler scheduler = getJobScheduler();
        if (scheduler == null) {
            Log.i(TAG, "scheduleJob: job scheduler is null for " + stubService);
            return null;
        }
        int result = scheduler.schedule(info);
        Log.i(TAG, "scheduleJob: jobId=" + info.getId() + ", result=" + result
                + ", stubService=" + stubService);
        if (result == JobScheduler.RESULT_FAILURE) {
            synchronized (mJobLock) {
                mJobRecords.remove(key);
                mOriginalServices.remove(key);
            }
            return null;
        }
        return info;
    }

    @Override
    public JobInfo getPendingJob(String processName, int jobId, int userId) throws RemoteException {
        String key = formatKey(processName, jobId);
        synchronized (mJobLock) {
            return withOriginalService(key, mJobRecords.get(key));
        }
    }

    @Override
    public List<JobInfo> getAllPendingJobs(String processName, int userId) throws RemoteException {
        List<JobInfo> jobs = new ArrayList<>();
        if (TextUtils.isEmpty(processName)) {
            return jobs;
        }
        synchronized (mJobLock) {
            for (Map.Entry<String, JobRecord> entry : mJobRecords.entrySet()) {
                if (!matchesProcess(entry.getKey(), processName)) {
                    continue;
                }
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
        ServiceInfo serviceInfo = resolveServiceInfo(info, userId);
        if (serviceInfo == null) {
            return -1;
        }
        ProcessRecord processRecord = ensureProcessRecord(serviceInfo, userId);

        JobRecord jobRecord = new JobRecord();
        jobRecord.mJobInfo = info;
        jobRecord.mServiceInfo = serviceInfo;
        String key = formatKey(processRecord.processName, info.getId());
        ComponentName stubService = toStubService(processRecord);
        synchronized (mJobLock) {
            mOriginalServices.put(key, componentName);
            mJobRecords.put(key, jobRecord);
        }
        mirror.android.app.job.JobInfo.service.set(info, stubService);

        JobScheduler scheduler = getJobScheduler();
        if (scheduler == null) {
            return -1;
        }
        return scheduler.enqueue(info, workItem);
    }

    private static ComponentName toStubService(ProcessRecord processRecord) {
        return new ComponentName(
                ProcessCore.getInstance().getHostPackageName(),
                StubManifest.getStubJobService(processRecord.vpid));
    }

    private static JobScheduler getJobScheduler() {
        return (JobScheduler) ProcessCore.getInstance().getContext()
                .getSystemService(Context.JOB_SCHEDULER_SERVICE);
    }

    /**
     * 把记录里被改写成 host stub 的 service 还原成 vapp 的原始组件。调用方需持有 {@link #mJobLock}。
     */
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
        if (TextUtils.isEmpty(processName)) {
            return;
        }
        Log.i(TAG, "cancelAll: processName=" + processName + ", userId=" + userId);
        JobScheduler scheduler = getJobScheduler();
        // 用迭代器边遍历边删，省掉原来"先收集 keysToRemove 再逐个 remove"的两趟。
        synchronized (mJobLock) {
            Iterator<Map.Entry<String, JobRecord>> iterator = mJobRecords.entrySet().iterator();
            while (iterator.hasNext()) {
                Map.Entry<String, JobRecord> entry = iterator.next();
                String key = entry.getKey();
                if (!matchesProcess(key, processName)) {
                    continue;
                }
                JobRecord jobRecord = entry.getValue();
                if (jobRecord != null && jobRecord.mJobInfo != null) {
                    Log.i(TAG, "cancelAll: cancel jobId=" + jobRecord.mJobInfo.getId()
                            + ", key=" + key);
                    if (scheduler != null) {
                        scheduler.cancel(jobRecord.mJobInfo.getId());
                    }
                }
                iterator.remove();
                mOriginalServices.remove(key);
            }
        }
    }

    @Override
    public int cancel(String processName, int jobId, int userId) throws RemoteException {
        if (TextUtils.isEmpty(processName)) {
            return jobId;
        }
        Log.i(TAG, "cancel: processName=" + processName + ", jobId=" + jobId
                + ", userId=" + userId);
        String key = formatKey(processName, jobId);
        JobRecord jobRecord;
        synchronized (mJobLock) {
            jobRecord = mJobRecords.remove(key);
            mOriginalServices.remove(key);
        }
        if (jobRecord != null && jobRecord.mJobInfo != null) {
            JobScheduler scheduler = getJobScheduler();
            if (scheduler != null) {
                Log.i(TAG, "cancel: cancel jobId=" + jobRecord.mJobInfo.getId());
                scheduler.cancel(jobRecord.mJobInfo.getId());
            }
        }
        return jobId;
    }

    private static String formatKey(String processName, int jobId) {
        return processName + "_" + jobId;
    }

    private static boolean matchesProcess(String key, String processName) {
        return key.startsWith(processName + "_");
    }

    @Override
    public void systemReady() {

    }
}
