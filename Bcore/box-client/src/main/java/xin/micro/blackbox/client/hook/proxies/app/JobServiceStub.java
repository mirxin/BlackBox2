package xin.micro.blackbox.client.hook.proxies.app;

import android.app.job.JobInfo;
import android.app.job.JobScheduler;
import android.app.job.JobWorkItem;
import android.content.Context;
import android.os.Build;
import android.os.IBinder;
import android.util.Log;

import java.lang.reflect.Method;
import java.util.List;

import mirror.android.app.job.IJobScheduler;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.MethodHook;
import xin.micro.blackbox.client.managers.BJobManager;
import xin.micro.blackbox.utils.compat.BuildCompat;
import xin.micro.blackbox.utils.compat.ParceledListSliceCompat;

/**
 * Created by Milk on 4/2/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class JobServiceStub extends BinderInvocationStub {
    public static final String TAG = "JobServiceStub";

    public JobServiceStub() {
        super(ServiceManager.getService.call(Context.JOB_SCHEDULER_SERVICE));
    }

    @Override
    protected Object getWho() {
        IBinder jobScheduler = ServiceManager.getService.call("jobscheduler");
        return IJobScheduler.Stub.asInterface.call(jobScheduler);
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.JOB_SCHEDULER_SERVICE);
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        // Ported from VirtualBox job/JobServiceStub: report the vapp's own pending jobs instead
        // of the host stub jobs that the real AMS knows about.
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            // Ported from VirtualBox job/JobServiceStub: the server rewrites the job to the host
            // stub and forwards to the system JobScheduler, so the real AMS call is replaced.
            addMethodHook(new MethodHook() {
                @Override
                protected String getMethodName() {
                    return "enqueue";
                }

                @Override
                protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                    Log.i(TAG, "enqueue: args=" + (args == null ? 0 : args.length));
                    if (args != null && args.length > 1
                            && args[0] instanceof JobInfo && args[1] instanceof JobWorkItem) {
                        int result = BJobManager.get().enqueue((JobInfo) args[0], (JobWorkItem) args[1]);
                        Log.i(TAG, "enqueue: jobId=" + ((JobInfo) args[0]).getId() + ", result=" + result);
                        return result;
                    }
                    return method.invoke(who, args);
                }
            });
        }
        addMethodHook(new MethodHook() {
            @Override
            protected String getMethodName() {
                return "getAllPendingJobs";
            }

            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                String processName = BClient.getClientConfig().processName;
                List<JobInfo> jobs = BJobManager.get().getAllPendingJobs(processName);
                Log.i(TAG, "getAllPendingJobs: processName=" + processName + ", count=" + (jobs == null ? 0 : jobs.size()));
                if (jobs == null) {
                    return method.invoke(who, args);
                }
                if (BuildCompat.isQ()) {
                    return ParceledListSliceCompat.create(jobs);
                }
                return jobs;
            }
        });
        addMethodHook(new MethodHook() {
            @Override
            protected String getMethodName() {
                return "getPendingJob";
            }

            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                if (args != null && args.length > 0 && args[0] instanceof Integer) {
                    int jobId = (Integer) args[0];
                    JobInfo job = BJobManager.get().getPendingJob(BClient.getClientConfig().processName, jobId);
                    Log.i(TAG, "getPendingJob: jobId=" + jobId + ", found=" + (job != null));
                    return job;
                }
                return method.invoke(who, args);
            }
        });
        addMethodHook(new MethodHook() {
            @Override
            protected String getMethodName() {
                return "schedule";
            }

            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                if (args == null || args.length == 0 || !(args[0] instanceof JobInfo)) {
                    Log.i(TAG, "schedule: invalid args");
                    return JobScheduler.RESULT_FAILURE;
                }
                JobInfo jobInfo = (JobInfo) args[0];
                Log.i(TAG, "schedule: originalJobId=" + jobInfo.getId() + ", pkg=" + jobInfo.getService());
                JobInfo proxyJobInfo = BJobManager.get().schedule(jobInfo);
                if (proxyJobInfo == null) {
                    Log.i(TAG, "schedule: blackbox scheduled failed, jobId=" + jobInfo.getId());
                    return JobScheduler.RESULT_FAILURE;
                }
                args[0] = proxyJobInfo;
                int result = (Integer) method.invoke(who, args);
                Log.i(TAG, "schedule: host result=" + result + ", jobId=" + jobInfo.getId());
                return result;
            }
        });
        addMethodHook(new MethodHook() {
            @Override
            protected String getMethodName() {
                return "cancel";
            }

            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                if (args != null && args.length > 0 && args[0] instanceof Integer) {
                    int jobId = (Integer) args[0];
                    int result = BJobManager.get().cancel(BClient.getClientConfig().processName, jobId);
                    Log.i(TAG, "cancel: processName=" + BClient.getClientConfig().processName + ", jobId=" + jobId + ", result=" + result);
                    return result;
                }
                return method.invoke(who, args);
            }
        });
        addMethodHook(new MethodHook() {
            @Override
            protected String getMethodName() {
                return "cancelAll";
            }

            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                String processName = BClient.getClientConfig().processName;
                BJobManager.get().cancelAll(processName);
                Log.i(TAG, "cancelAll: processName=" + processName + ", handledByBlackBox=true");
                return 0;
            }
        });
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }
}
