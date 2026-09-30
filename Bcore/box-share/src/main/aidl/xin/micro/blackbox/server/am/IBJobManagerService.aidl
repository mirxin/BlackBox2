// IBJobManagerService.aidl
package xin.micro.blackbox.server.am;

import android.content.Intent;
import android.content.ComponentName;
import android.os.IBinder;
import android.app.job.JobInfo;
import android.app.job.JobWorkItem;
import java.util.List;

import java.lang.String;

import xin.micro.blackbox.entity.JobRecord;

// Declare any non-default types here with import statements

interface IBJobManagerService {
    JobInfo schedule(in JobInfo info, int userId);
    JobRecord queryJobRecord(String processName, int jobId, int userId);
    void cancelAll(String processName, int userId);
    int cancel(String processName, int jobId, int userId);

    JobInfo getPendingJob(String processName, int jobId, int userId);
    List<JobInfo> getAllPendingJobs(String processName, int userId);

    int enqueue(in JobInfo job, in JobWorkItem workItem, int userId);

}
