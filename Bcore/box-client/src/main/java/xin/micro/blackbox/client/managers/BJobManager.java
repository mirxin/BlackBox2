package xin.micro.blackbox.client.managers;

import android.app.job.JobInfo;
import android.app.job.JobWorkItem;

import java.util.List;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.entity.JobRecord;
import xin.micro.blackbox.server.am.IBJobManagerService;
import xin.micro.blackbox.share.ServicesNames;

public class BJobManager extends BlackManager<IBJobManagerService> {
    private static final BJobManager jobManager = new BJobManager();

    public static BJobManager get() {
        return jobManager;
    }

    @Override
    protected String getServiceName() {
        return ServicesNames.JOB_MANAGER;
    }

    public JobInfo schedule(JobInfo info) {
        if (info == null) {
            return null;
        }
        return call(s -> s.schedule(info, BClient.getUserId()), null);
    }

    public JobRecord queryJobRecord(String processName, int jobId) {
        return call(s -> s.queryJobRecord(processName, jobId, BClient.getUserId()), null);
    }

    public int enqueue(JobInfo job, JobWorkItem workItem) {
        return call(s -> s.enqueue(job, workItem, BClient.getUserId()), -1);
    }

    public JobInfo getPendingJob(String processName, int jobId) {
        return call(s -> s.getPendingJob(processName, jobId, BClient.getUserId()), null);
    }

    public List<JobInfo> getAllPendingJobs(String processName) {
        return call(s -> s.getAllPendingJobs(processName, BClient.getUserId()), null);
    }

    public void cancelAll(String processName) {
        run(s -> s.cancelAll(processName, BClient.getUserId()));
    }

    public int cancel(String processName, int jobId) {
        return call(s -> s.cancel(processName, jobId, BClient.getUserId()), -1);
    }
}
