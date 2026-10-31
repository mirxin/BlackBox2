package xin.micro.blackbox.client.managers;

import android.app.job.JobInfo;
import android.app.job.JobWorkItem;
import android.os.RemoteException;

import java.util.List;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.entity.JobRecord;
import xin.micro.blackbox.server.am.IBJobManagerService;
import xin.micro.blackbox.share.ServicesNames;

/**
 * Created by Milk on 4/14/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class BJobManager extends BlackManager<IBJobManagerService> {
    private static final BJobManager sJobManager = new BJobManager();

    public static BJobManager get() {
        return sJobManager;
    }

    @Override
    protected String getServiceName() {
        return ServicesNames.JOB_MANAGER;
    }

    public JobInfo schedule(JobInfo info) {
        if (info == null) {
            return null;
        }
        IBJobManagerService service = getService();
        if (service == null) {
            return null;
        }
        try {
            return service.schedule(info, BClient.getUserId());
        } catch (RemoteException e) {
            e.printStackTrace();
        }
        return null;
    }

    public JobRecord queryJobRecord(String processName, int jobId) {
        IBJobManagerService service = getService();
        if (service == null) {
            return null;
        }
        try {
            return service.queryJobRecord(processName, jobId, BClient.getUserId());
        } catch (RemoteException e) {
            e.printStackTrace();
        }
        return null;
    }

    public int enqueue(JobInfo job, JobWorkItem workItem) {
        IBJobManagerService service = getService();
        if (service == null) {
            return -1;
        }
        try {
            return service.enqueue(job, workItem, BClient.getUserId());
        } catch (RemoteException e) {
            e.printStackTrace();
        }
        return -1;
    }

    public JobInfo getPendingJob(String processName, int jobId) {
        IBJobManagerService service = getService();
        if (service == null) {
            return null;
        }
        try {
            return service.getPendingJob(processName, jobId, BClient.getUserId());
        } catch (RemoteException e) {
            e.printStackTrace();
        }
        return null;
    }

    public List<JobInfo> getAllPendingJobs(String processName) {
        IBJobManagerService service = getService();
        if (service == null) {
            return null;
        }
        try {
            return service.getAllPendingJobs(processName, BClient.getUserId());
        } catch (RemoteException e) {
            e.printStackTrace();
        }
        return null;
    }

    public void cancelAll(String processName) {
        IBJobManagerService service = getService();
        if (service == null) {
            return;
        }
        try {
            service.cancelAll(processName, BClient.getUserId());
        } catch (RemoteException e) {
            e.printStackTrace();
        }
    }

    public int cancel(String processName, int jobId) {
        IBJobManagerService service = getService();
        if (service == null) {
            return -1;
        }
        try {
            return service.cancel(processName, jobId, BClient.getUserId());
        } catch (RemoteException e) {
            e.printStackTrace();
        }
        return -1;
    }
}
