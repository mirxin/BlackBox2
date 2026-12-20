package xin.micro.blackbox.client.stub;

import android.app.job.JobParameters;
import android.app.job.JobService;
import android.content.res.Configuration;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.managers.BJobManager;
import xin.micro.blackbox.entity.JobRecord;

public class ClientJobServiceManager {
    public static final String TAG = "ClientJobServiceManager";

    private static final ClientJobServiceManager serviceManager = new ClientJobServiceManager();
    private final Map<Integer, JobRecord> jobRecords = new HashMap<>();

    public static ClientJobServiceManager get() {
        return serviceManager;
    }

    // One failing virtual JobService must not stop the rest.
    private void forEachJobService(JobServiceAction action) {
        for (JobRecord jobRecord : jobRecords.values()) {
            JobService jobService = jobRecord.jobService;
            if (jobService == null) {
                continue;
            }
            try {
                action.apply(jobService);
            } catch (Throwable e) {
                Log.w(TAG, "job service lifecycle callback failed", e);
            }
        }
    }

    public boolean onStartJob(JobParameters params) {
        JobService jobService = getJobService(params.getJobId());
        if (jobService == null) {
            return false;
        }
        try {
            return jobService.onStartJob(params);
        } catch (Exception e) {
            Log.w(TAG, "jobService.onStartJob failed", e);
        }
        return false;
    }

    public boolean onStopJob(JobParameters params) {
        JobService jobService = getJobService(params.getJobId());
        if (jobService == null) {
            return false;
        }
        boolean b = jobService.onStopJob(params);
        jobService.onDestroy();
        synchronized (jobRecords) {
            jobRecords.remove(params.getJobId());
        }
        return b;
    }

    /** No-op: JobService lifetime is driven by onStopJob's jobId, not by stub destruction. */
    public void onDestroy() {
    }

    public void onConfigurationChanged(final Configuration newConfig) {
        forEachJobService(new JobServiceAction() {
            @Override
            public void apply(JobService jobService) {
                jobService.onConfigurationChanged(newConfig);
            }
        });
    }

    public void onLowMemory() {
        forEachJobService(new JobServiceAction() {
            @Override
            public void apply(JobService jobService) {
                jobService.onLowMemory();
            }
        });
    }

    public void onTrimMemory(final int level) {
        forEachJobService(new JobServiceAction() {
            @Override
            public void apply(JobService jobService) {
                jobService.onTrimMemory(level);
            }
        });
    }

    JobService getJobService(int jobId) {
        synchronized (jobRecords) {
            JobRecord jobRecord = jobRecords.get(jobId);
            if (jobRecord != null && jobRecord.jobService != null) {
                return jobRecord.jobService;
            }
            try {
                JobRecord record = BJobManager.get().queryJobRecord(BClient.getClientConfig().processName, jobId);
                if (record == null) {
                    return null;
                }
                record.jobService = BClient.getClient().createJobService(record.serviceInfo);
                jobRecords.put(jobId, record);
                return record.jobService;
            } catch (Throwable t) {
                Log.w(TAG, "unable to create job service " + jobId, t);
            }
            return null;
        }
    }

    private interface JobServiceAction {
        void apply(JobService jobService);
    }
}
