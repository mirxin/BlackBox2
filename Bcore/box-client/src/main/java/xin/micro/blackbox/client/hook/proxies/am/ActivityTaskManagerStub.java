package xin.micro.blackbox.client.hook.proxies.am;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/**
 * Created by Milk on 3/31/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 *
 * <p>{@code android.app.IActivityTaskManager}（服务名 {@code "activity_task"}，Q 起才有）的
 * hook，走 native binder 拦截（{@link NativeBinderRegistry} + {@link BinderMethodHook}）。</p>
 *
 * <h3>迁移前那条路为什么必须换掉</h3>
 *
 * <p>本类原来继承 {@code ClassInvocationStub}：那条路径的 {@code queryLocalInterface()} 会把
 * {@link java.lang.reflect.Proxy} 交给调用方，而 {@code IActivityTaskManager} 在 R+ 上会被访客的
 * native 代码（JNI CallObjectMethod / CallIntMethod）直接调用，ART CheckJNI 会拿 Proxy 自己的
 * dex cache 去索引 shorty，签名对不上就直接 abort（知识库 §3.3）。迁移前的绕行方案是
 * 「先包一层真实 Binder 桥再让 {@code Stub.asInterface} 生成 dex 定义的代理」
 * （{@code InvocationBridgeBinder}）。</p>
 *
 * <p>现在整条代理链都不需要了：{@code ServiceManager.sCache} 里装的是<b>真实</b>
 * {@code IActivityTaskManager}，拦截发生在更下面的 {@code IPCThreadState::transact}。
 * 因此 {@code inject()}（往 {@code sCache} 里塞 proxy）与 {@code createProxyInvocation()}
 * 一并删除。</p>
 *
 * <h3>hook 集合</h3>
 *
 * <p>全部来自 {@link CommonStub}，与 {@link ActivityManagerStub} 共用同一组 hook 类、但用各自的
 * 服务名（{@code "activity_task"}）实例化 —— ask-real 必须问到同一族的真实服务上。</p>
 *
 * <p>迁移前 {@code onBindMethod()} 里只有 9 条；本类<b>没有</b>额外增加
 * {@code startNextMatchingActivity} / {@code getPackageAskScreenCompat} /
 * {@code setPackageAskScreenCompat}（它们在 AIDL 里确实属于本接口，但迁移前的
 * {@code ActivityManagerStub} 把它们 put 在了 {@code "activity"} 上，这里沿用既有的归属，
 * 不在本批次改变拦截目标）。</p>
 */
public final class ActivityTaskManagerStub {
    public static final String TAG = "ActivityTaskManager";

    /**
     * AIDL 的 {@code DESCRIPTOR}，与 framework 里逐字一致。
     */
    private static final String DESCRIPTOR = "android.app.IActivityTaskManager";
    /**
     * {@code ServiceManager} 里的名字。
     */
    private static final String SERVICE = "activity_task";

    private ActivityTaskManagerStub() {
    }

    /**
     * 登记 {@code activity_task} 服务。幂等（由 {@link NativeBinderRegistry#register} 保证）。
     *
     * <p>本方法由 {@code NativeBinderInterceptors.install()} 调用；外层 {@code catch (Throwable)}
     * 是必须的 —— 注册期异常会打断 {@code HookManager.init()} 后续所有服务。</p>
     */
    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            // Q 之前没有 activity_task 服务 / 接口：跳过即可，老 ROM 上本来就只有 AM 那套。
            Log.w(TAG, DESCRIPTOR + " unavailable; activity_task hooks stay un-installed");
            return;
        }
        try {
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, buildHooks()));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register the activity_task hooks", t);
        }
    }

    private static Map<String, BinderMethodHook> buildHooks() {
        final Map<String, BinderMethodHook> hooks = new HashMap<>();
        // 这 9 条就是迁移前 onBindMethod() 的全部内容，顺序与归属保持原样。
        hooks.put("startActivity", new CommonStub.StartActivity(SERVICE, 3));
        hooks.put("startActivities", new CommonStub.StartActivities(SERVICE, 3));
        hooks.put("activityDestroyed", new CommonStub.ActivityDestroyed(SERVICE));
        hooks.put("activityResumed", new CommonStub.ActivityResumed(SERVICE));
        hooks.put("finishActivity", new CommonStub.FinishActivity(SERVICE));
        hooks.put("getCallingPackage", new CommonStub.GetCallingPackage(SERVICE));
        hooks.put("getCallingActivity", new CommonStub.GetCallingActivity(SERVICE));
        hooks.put("getTasks", new CommonStub.GetTasks(SERVICE));
        hooks.put("setTaskDescription", new CommonStub.SetTaskDescription(SERVICE));
        return hooks;
    }
}
