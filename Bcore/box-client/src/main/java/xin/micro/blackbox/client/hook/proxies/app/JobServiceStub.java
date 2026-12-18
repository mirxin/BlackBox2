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

/**
 * {@code android.app.job.IJobScheduler}（{@code ServiceManager} 名 {@code jobscheduler}）的 hook，
 * 走 native binder 拦截。
 *
 * <p>作业调度整段由 BlackBox 自己的 {@link BJobManager} 在<b>本地</b>接管：访客提交的
 * {@code JobInfo} 会被重写成「宿主进程的桩任务 + 访客真实 JobInfo」，取消 / 查询也只回答
 * 访客自己的那一批。因此这里绝大多数方法都是<b>截断型</b>：算出结果直接返回，根本不落到
 * 真实 {@code JobSchedulerService}。</p>
 *
 * <h3>与旧实现的差异</h3>
 * <ul>
 *   <li>不再继承 {@code BinderInvocationStub}，不再 {@code replaceSystemService}；拦截点在
 *       {@code IPCThreadState::transact} 上，早于 binder 驱动。</li>
 *   <li>{@code schedule} 旧实现是「改 {@code args[0]} 成桩 JobInfo 再 {@code method.invoke}」。
 *       新模型下改 {@code args} 不影响 native 的转发（转发用的是调用方的原始 {@code Parcel}），
 *       所以改成「带着桩 JobInfo 自己问一次真实服务」（{@link #SERVICE}），
 *       靠同接口重入闸门避免递归。</li>
 *   <li>{@code cancel} / {@code cancelAll} 声明为 {@code void}：截断时必须声明
 *       {@code returnsNullResult()}，否则会被判成「不拦截」而转发给真实服务。</li>
 * </ul>
 */
public final class JobServiceStub {

    public static final String TAG = "JobServiceStub";

    /**
     * AIDL 的 {@code DESCRIPTOR}，见 {@code frameworks/base/apex/jobscheduler/.../IJobScheduler.aidl}。
     */
    private static final String DESCRIPTOR = "android.app.job.IJobScheduler";
    /**
     * {@code Context.JOB_SCHEDULER_SERVICE}。
     */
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
            // {JobInfo, JobWorkItem} 版本只有 Android 8+ 有；老 ROM 上 args 形态不同，
            // 与旧实现一致地只在 O+ 登记。
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                hooks.put("enqueue", new EnqueueHook());
            }
            hooks.put("getAllPendingJobs", new GetAllPendingJobsHook());
            hooks.put("getPendingJob", new GetPendingJobHook());
            hooks.put("schedule", new ScheduleHook());
            // cancel(int) / cancelAll() 在 AIDL 里都是 void。
            hooks.put("cancel", new CancelHook());
            hooks.put("cancelAll", new CancelAllHook());

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register job hooks", t);
        }
    }

    /**
     * 取当前访客进程名（{@code BJobManager} 按它分桶）。
     */
    private static String processName() {
        return BClient.getClientConfig().processName;
    }

    /**
     * {@code int enqueue(JobInfo job, JobWorkItem work)}。
     *
     * <p>参数形态对不上（老版本只有一个 {@code JobInfo}）时返回 null 放行原事务，与不装 hook
     * 时一致。</p>
     */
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

    /**
     * {@code ParceledListSlice getAllPendingJobs()}：直接回答访客自己的待执行作业。
     *
     * <p>旧实现里 {@code jobs == null} 时回退 {@code method.invoke}；这里返回 null 即可，
     * {@code dispatch} 会原样转发。
     */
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
                // Q+ 的 AIDL 声明是 ParceledListSlice，旧实现靠进程内动态代理绕过打包，
                // 现在必须自己包成切片，否则客户端按切片去读会得到错误格式。
                return ParceledListSliceCompat.create(jobs);
            }
            return jobs;
        }
    }

    /**
     * {@code JobInfo getPendingJob(int jobId)}。
     */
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
            // 「访客没有这个 jobId」的正确答案就是 null。若不声明，dispatch 会判成「不拦截」
            // 并转发给真实服务，那里会把<b>宿主</b>的同 id 任务返回给访客（信息泄露）。
            // 参数形态对不上时同理：访客的作业从未以自己包名在系统里登记过，转发没有意义。
            return true;
        }
    }

    /**
     * {@code int schedule(JobInfo job)}：把访客 JobInfo 换成宿主侧桩任务后问真实服务。
     *
     * <p>换不出来（{@code BJobManager.schedule} 返回 null）时与旧实现一样回答
     * {@link JobScheduler#RESULT_FAILURE}。真实调用抛异常时也给 {@code RESULT_FAILURE}，
     * 否则 null 会让 {@code dispatch} 转发<b>原始</b>（访客）JobInfo，等于绕过整段改写。</p>
     */
    static final class ScheduleHook extends BinderMethodHook {
        private static final String METHOD = "schedule";

        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length == 0 || !(args[0] instanceof JobInfo)) {
                Log.i(TAG, "schedule: invalid args");
                return JobScheduler.RESULT_FAILURE;
            }
            JobInfo jobInfo = (JobInfo) args[0];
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
                Log.w(TAG, "schedule: host call failed, jobId=" + jobInfo.getId(), t);
                return JobScheduler.RESULT_FAILURE;
            }
        }
    }

    /**
     * {@code void cancel(int jobId)}：只取消访客自己的作业，绝不落到真实服务。
     */
    static final class CancelHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof Integer) {
                int jobId = (Integer) args[0];
                String processName = processName();
                int result = BJobManager.get().cancel(processName, jobId);
                Log.i(TAG, "cancel: processName=" + processName
                        + ", jobId=" + jobId + ", result=" + result);
                // void 方法：返回 null + returnsNullResult()==true 表示「本地处理完毕」。
                return null;
            }
            return null;
        }

        @Override
        protected boolean returnsNullResult() {
            // 参数形态对不上时也要拦：真实服务里这批作业根本不存在（访客的 JobInfo 从未
            // 以自己的包名登记过），转发只会让系统报「未知 jobId」。因此无条件截断。
            return true;
        }
    }

    /**
     * {@code void cancelAll()}：只清访客自己的那一批。
     */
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
            // void 方法：必须显式声明，否则 {@code dispatch} 会判成「不拦截」并转发给真实服务，
            // 那里会把宿主侧桩任务一起取消掉。
            return true;
        }
    }
}
