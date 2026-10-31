package xin.micro.blackbox.client.stub;

import android.app.job.JobParameters;
import android.app.job.JobService;
import android.content.res.Configuration;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.managers.BJobManager;
import xin.micro.blackbox.entity.JobRecord;

/**
 * Created by Milk on 4/1/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
//原位于server目录 后micro迁移（包名与目录已对齐）
public class ClientJobServiceManager {
    private static final ClientJobServiceManager sServiceManager = new ClientJobServiceManager();
    private final Map<Integer, JobRecord> mJobRecords = new HashMap<>();

    public static ClientJobServiceManager get() {
        return sServiceManager;
    }

    private interface JobServiceAction {
        void apply(JobService jobService);
    }

    /** 把生命周期回调广播给所有已创建的虚拟 JobService，单个失败不影响其它。 */
    private void forEachJobService(JobServiceAction action) {
        for (JobRecord jobRecord : mJobRecords.values()) {
            JobService jobService = jobRecord.mJobService;
            if (jobService == null) {
                continue;
            }
            try {
                action.apply(jobService);
            } catch (Throwable e) {
                e.printStackTrace();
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
            e.printStackTrace();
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
        synchronized (mJobRecords) {
            mJobRecords.remove(params.getJobId());
        }
        return b;
    }

    /**
     * StubJobService 被销毁时的回调。
     * 这里刻意保持空实现：JobService 的存活由 {@link #onStopJob} 的 jobId 生命周期驱动，
     * 而 stub 组件的销毁粒度与虚拟 JobService 不一致，在这里统一 onDestroy 会造成重复销毁。
     */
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
        synchronized (mJobRecords) {
            JobRecord jobRecord = mJobRecords.get(jobId);
            if (jobRecord != null && jobRecord.mJobService != null) {
                return jobRecord.mJobService;
            }
            try {
                JobRecord record = BJobManager.get().queryJobRecord(BClient.getClientConfig().processName, jobId);
                if (record == null) {
                    // 服务端没有该 job 的记录（已取消/进程重启过），直接放弃，避免 NPE
                    return null;
                }
                record.mJobService = BClient.getClient().createJobService(record.mServiceInfo);
                mJobRecords.put(jobId, record);
                return record.mJobService;
            } catch (Throwable t) {
                t.printStackTrace();
            }
            return null;
        }
    }
}
