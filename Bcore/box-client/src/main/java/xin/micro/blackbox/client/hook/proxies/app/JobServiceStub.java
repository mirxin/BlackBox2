package xin.micro.blackbox.client.hook.proxies.app;

import android.app.job.JobInfo;
import android.app.job.JobScheduler;
import android.app.job.JobWorkItem;
import android.content.Context;
import android.os.Build;
import android.os.IBinder;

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
                    if (args != null && args.length > 1
                            && args[0] instanceof JobInfo && args[1] instanceof JobWorkItem) {
                        return BJobManager.get().enqueue((JobInfo) args[0], (JobWorkItem) args[1]);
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
                List<JobInfo> jobs = BJobManager.get()
                        .getAllPendingJobs(BClient.getClientConfig().processName);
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
                    return BJobManager.get()
                            .getPendingJob(BClient.getClientConfig().processName, (Integer) args[0]);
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
                    return JobScheduler.RESULT_FAILURE;
                }
                JobInfo jobInfo = (JobInfo) args[0];
                JobInfo proxyJobInfo = BJobManager.get()
                        .schedule(jobInfo);
                if (proxyJobInfo == null) {
                    return JobScheduler.RESULT_FAILURE;
                }
                args[0] = proxyJobInfo;
                return method.invoke(who, args);
            }
        });
        addMethodHook(new MethodHook() {
            @Override
            protected String getMethodName() {
                return "cancel";
            }

            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                args[0] = BJobManager.get()
                        .cancel(BClient.getClientConfig().processName, (Integer) args[0]);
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
                BJobManager.get().cancelAll(BClient.getClientConfig().processName);
                return method.invoke(who, args);
            }
        });
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }
}
