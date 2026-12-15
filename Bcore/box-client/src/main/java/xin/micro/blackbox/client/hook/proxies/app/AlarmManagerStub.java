package xin.micro.blackbox.client.hook.proxies.app;

import android.os.Build;
import android.os.WorkSource;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.share.process.ProcessCore;

/**
 * {@code android.app.IAlarmManager}（{@code ServiceManager} 名 {@code alarm}）的 hook。
 *
 * <p>原实现继承 {@code BinderInvocationStub}，靠 {@code java.lang.reflect.Proxy} 替换
 * {@code ServiceManager.sCache} 里的 {@code alarm}、再改写 {@code AlarmManager.mService}。
 * 现在整条注入链都不需要了：调用发出时在本进程的 {@code IPCThreadState::transact} 上被 native
 * 拦下，按描述符查表后回调本类登记的 hook，因此不再有 proxy 对象流进 JNI（CheckJNI 会因
 * {@code Proxy} 的 dex cache 与接口方法 dex_method_index 不同源而 abort，见知识库 §3.3）。</p>
 *
 * <h3>两条能力差异，以及本类的应对</h3>
 * <ul>
 *   <li><b>改 {@code args} 后「放行」是无效的</b>：native 转发送出的是调用方的原始
 *       {@code Parcel}，{@code dispatch} 里解码出来的 {@code Object[]} 只是副本。所以
 *       {@code set} 不能像以前那样「改参数 → {@code method.invoke}」，必须带着改写后的参数
 *       自己再问一次真实服务（{@link #SERVICE}），靠 {@code binder_hook.c} 的同接口重入闸门
 *       避免递归。</li>
 *   <li><b>注册期不再「替换系统服务」</b>：{@code replaceSystemService} 与
 *       {@code AlarmManager.mService} 的写入都删掉了。拦截点在 binder 驱动之前，所有拿到真实
 *       {@code IAlarmManager} 的对象都会命中。</li>
 * </ul>
 */
public final class AlarmManagerStub {

    private static final String TAG = "AlarmManagerStub";

    /** AIDL 的 {@code DESCRIPTOR}，见 {@code frameworks/base/apex/jobscheduler/.../IAlarmManager.aidl}。 */
    private static final String DESCRIPTOR = "android.app.IAlarmManager";
    /** {@code Context.ALARM_SERVICE}。 */
    private static final String SERVICE = "alarm";

    private AlarmManagerStub() {
    }

    /**
     * 登记 {@code alarm} 上全部 hook。幂等（由 {@link NativeBinderRegistry#register} 保证）。
     */
    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; alarm hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("set", new SetHook());
            hooks.put("setTime", new ConstantHook(Boolean.FALSE));
            // void 方法：正确答案就是「什么都不做」，必须声明 returnsNullResult()。
            hooks.put("setTimeZone", new ConstantHook(null, true));

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // 注册期异常会打断 HookManager.init() 后续所有服务。闹钟这一套失败只意味着
            // 「闹钟按访客包名落到真实服务」，必须降级而不是崩掉初始化。
            Log.e(TAG, "unable to register alarm hooks", t);
        }
    }

    /** 固定返回值；{@code interceptNull} 用于 {@code void} 方法 / 「正确答案就是 null」。 */
    static final class ConstantHook extends BinderMethodHook {
        private final Object result;
        private final boolean interceptNull;

        ConstantHook(Object result) {
            this(result, false);
        }

        ConstantHook(Object result, boolean interceptNull) {
            this.result = result;
            this.interceptNull = interceptNull;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            return result;
        }

        @Override
        protected boolean returnsNullResult() {
            return interceptNull;
        }
    }

    /**
     * {@code set(callingPackage, type, triggerAtTime, windowLength, interval, flags,
     * operation, listener, listenerTag, workSource, alarmClock)}。
     *
     * <p>与旧实现逐字一致：把 {@code callingPackage} 换成宿主包名、把 {@code WorkSource}
     * 抹成 null（否则真实服务会按访客的 work source 归因，触发
     * "WorkSource is not in uid" 之类拒绝），然后带着改写后的参数问真实服务。</p>
     *
     * <p>{@code set} 声明为 {@code void}，所以「真实服务返回 null」并不代表「不拦截」：
     * {@code dispatch} 会把 null 当成放行、原样转发<b>未改写</b>的参数。因此本 hook 必须声明
     * {@link #returnsNullResult()} 为 {@code true}，让「已经问过真实服务」这件事本身成为
     * 截断依据。</p>
     */
    static final class SetHook extends BinderMethodHook {
        private static final String METHOD = "set";

        @Override
        protected Object beforeHook(Object[] args) {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N
                    && args != null && args.length > 0 && args[0] instanceof String) {
                args[0] = ProcessCore.getInstance().getHostPackageName();
            }
            if (args != null) {
                for (int i = 0; i < args.length; i++) {
                    if (args[i] instanceof WorkSource) {
                        args[i] = null;
                        break;
                    }
                }
            }
            try {
                return NativeCalls.call(SERVICE, METHOD, args);
            } catch (Throwable e) {
                // 精确闹钟在 Android 12+ 需要宿主声明 SCHEDULE_EXACT_ALARM / USE_EXACT_ALARM
                // （已在 Bcore 的 AndroidManifest 中补上）。这里不再打印完整堆栈：否则每次
                // 心跳都会刷一大段 InvocationTargetException，把真正的日志淹掉。
                Log.w(TAG, "alarm set rejected: " + rootCause(e));
            }
            return null;
        }

        @Override
        protected boolean returnsNullResult() {
            // set 是 void：真实调用「成功但没有返回值」也必须算已处理，否则会被判成不拦截，
            // 从而把带访客包名的原始事务转发出去，改写白做。
            return true;
        }
    }

    private static Throwable rootCause(Throwable t) {
        Throwable c = t;
        while (c.getCause() != null && c.getCause() != c) {
            c = c.getCause();
        }
        return c;
    }
}
