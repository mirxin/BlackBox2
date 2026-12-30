/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
package xin.micro.blackbox.client.hook.proxies.app;

import android.app.job.JobInfo;
import android.app.job.JobScheduler;
import android.app.job.JobWorkItem;
import android.os.Build;
import android.util.Log;

import java.util.HashMap;
import java.util.List;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.managers.BJobManager;
import xin.micro.blackbox.utils.compat.BuildCompat;
import xin.micro.blackbox.utils.compat.ParceledListSliceCompat;

public final class JobServiceStub {

    public static final String TAG = "JobServiceStub";

    private static final String DESCRIPTOR = "android.app.job.IJobScheduler";
    private static final String SERVICE = "jobscheduler";

    private JobServiceStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; job hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            // enqueue(JobInfo, JobWorkItem) only exists on Android O+.
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                hooks.put("enqueue", new EnqueueHook());
            }
            hooks.put("getAllPendingJobs", new GetAllPendingJobsHook());
            hooks.put("getPendingJob", new GetPendingJobHook());
            hooks.put("schedule", new ScheduleHook());
            hooks.put("cancel", new CancelHook());
            hooks.put("cancelAll", new CancelAllHook());

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register job hooks", t);
        }
    }

    private static String processName() {
        return BClient.getClientConfig().processName;
    }

    static final class EnqueueHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            Log.i(TAG, "enqueue: args=" + (args == null ? 0 : args.length));
            if (args != null && args.length > 1
                    && args[0] instanceof JobInfo && args[1] instanceof JobWorkItem) {
                int result = BJobManager.get().enqueue((JobInfo) args[0], (JobWorkItem) args[1]);
                Log.i(TAG, "enqueue: jobId=" + ((JobInfo) args[0]).getId() + ", result=" + result);
                return result;
            }
            return null;
        }
    }

    static final class GetAllPendingJobsHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String processName = processName();
            List<JobInfo> jobs = BJobManager.get().getAllPendingJobs(processName);
            Log.i(TAG, "getAllPendingJobs: processName=" + processName
                    + ", count=" + (jobs == null ? 0 : jobs.size()));
            if (jobs == null) {
                return null;
            }
            if (BuildCompat.isQ()) {
                // Q+ declares ParceledListSlice as the return type.
                return ParceledListSliceCompat.create(jobs);
            }
            return jobs;
        }
    }

    static final class GetPendingJobHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof Integer) {
                int jobId = (Integer) args[0];
                JobInfo job = BJobManager.get().getPendingJob(processName(), jobId);
                Log.i(TAG, "getPendingJob: jobId=" + jobId + ", found=" + (job != null));
                return job;
            }
            return null;
        }

        @Override
        protected boolean returnsNullResult() {
            // null is the valid answer for a missing job; claiming prevents the host's same-id job leaking.
            return true;
        }
    }

    static final class ScheduleHook extends BinderMethodHook {
        private static final String METHOD = "schedule";

        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length == 0 || !(args[0] instanceof JobInfo jobInfo)) {
                Log.i(TAG, "schedule: invalid args");
                return JobScheduler.RESULT_FAILURE;
            }
            Log.i(TAG, "schedule: originalJobId=" + jobInfo.getId()
                    + ", pkg=" + jobInfo.getService());
            JobInfo proxyJobInfo = BJobManager.get().schedule(jobInfo);
            if (proxyJobInfo == null) {
                Log.i(TAG, "schedule: blackbox scheduled failed, jobId=" + jobInfo.getId());
                return JobScheduler.RESULT_FAILURE;
            }
            final Object[] rewritten = args.clone();
            rewritten[0] = proxyJobInfo;
            try {
                Object result = NativeCalls.call(SERVICE, METHOD, rewritten);
                Log.i(TAG, "schedule: host result=" + result + ", jobId=" + jobInfo.getId());
                return result;
            } catch (Throwable t) {
                // Returning null would forward the original guest JobInfo.
                Log.w(TAG, "schedule: host call failed, jobId=" + jobInfo.getId(), t);
                return JobScheduler.RESULT_FAILURE;
            }
        }
    }

    static final class CancelHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof Integer) {
                int jobId = (Integer) args[0];
                String processName = processName();
                int result = BJobManager.get().cancel(processName, jobId);
                Log.i(TAG, "cancel: processName=" + processName
                        + ", jobId=" + jobId + ", result=" + result);
                return null;
            }
            return null;
        }

        @Override
        protected boolean returnsNullResult() {
            // void cancel(): always intercept locally, even when the args shape is unexpected.
            return true;
        }
    }

    static final class CancelAllHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String processName = processName();
            BJobManager.get().cancelAll(processName);
            Log.i(TAG, "cancelAll: processName=" + processName
                    + ", handledByBlackBox=true");
            return null;
        }

        @Override
        protected boolean returnsNullResult() {
            // void cancelAll(): must claim, or the real service cancels the host's stub jobs too.
            return true;
        }
    }
}
