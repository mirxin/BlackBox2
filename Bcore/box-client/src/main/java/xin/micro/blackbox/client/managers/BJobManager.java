package xin.micro.blackbox.client.managers;

import android.app.job.JobInfo;
import android.app.job.JobWorkItem;
import android.os.IBinder;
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
public class BJobManager {
    private static BJobManager sJobManager = new BJobManager();

    public static BJobManager get() {
        return sJobManager;
    }

    private IBJobManagerService mService;

    public JobInfo schedule(JobInfo info) {
        if (info == null) {
            return null;
        }
        try {
            IBJobManagerService service = getService();
            return service == null ? null : service.schedule(info, BClient.getUserId());
        } catch (RemoteException e) {
            e.printStackTrace();
        }
        return null;
    }

    public JobRecord queryJobRecord(String processName, int jobId) {
        try {
            return getService().queryJobRecord(processName, jobId, BClient.getUserId());
        } catch (RemoteException e) {
            e.printStackTrace();
        }
        return null;
    }

    public int enqueue(JobInfo job, JobWorkItem workItem) {
        try {
            return getService().enqueue(job, workItem, BClient.getUserId());
        } catch (RemoteException e) {
            e.printStackTrace();
        }
        return -1;
    }

    public JobInfo getPendingJob(String processName, int jobId) {
        try {
            return getService().getPendingJob(processName, jobId, BClient.getUserId());
        } catch (RemoteException e) {
            e.printStackTrace();
        }
        return null;
    }

    public List<JobInfo> getAllPendingJobs(String processName) {
        try {
            return getService().getAllPendingJobs(processName, BClient.getUserId());
        } catch (RemoteException e) {
            e.printStackTrace();
        }
        return null;
    }

    public void cancelAll(String processName) {
        try {
            getService().cancelAll(processName, BClient.getUserId());
        } catch (RemoteException e) {
            e.printStackTrace();
        }
    }

    public int cancel(String processName, int jobId) {
        try {
            return getService().cancel(processName, jobId, BClient.getUserId());
        } catch (RemoteException e) {
            e.printStackTrace();
        }
        return -1;
    }

    private IBJobManagerService getService() {
        if (mService != null && mService.asBinder().isBinderAlive()) {
            return mService;
        }
        IBinder binder = ServicesMain.getInstance().getService(ServicesNames.JOB_MANAGER);
        if (binder == null) {
            return null;
        }
        mService = IBJobManagerService.Stub.asInterface(binder);
        return mService;
    }
}
