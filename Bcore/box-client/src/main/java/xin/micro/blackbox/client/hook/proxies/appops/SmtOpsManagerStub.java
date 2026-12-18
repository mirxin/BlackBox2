package xin.micro.blackbox.client.hook.proxies.appops;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.hook.proxies.appos.AppOpsManagerStub;

/**
 * 三星 {@code smtops} 服务的 hook：它是 One UI 上另一份 {@code IAppOpsService} 形态，
 * 入口集合与 appops 基本一致。
 *
 * <p>实现完全复用 {@link AppOpsManagerStub#bindHooks}：那套「改写 (uid, package) 成宿主身份 →
 * 自己问一次真实服务」的逻辑与服务名无关，只是把 {@code SERVICE} / {@code DESCRIPTOR} 换掉。
 * 这样两处不会各自漂移（旧实现那份 {@code AllFilesAccessAppOpHook} 的调用参数就是抄来的）。</p>
 *
 * <p>服务在非三星机器上根本不存在，{@code Class.forName} 会失败 —— 此时直接跳过，不抛。</p>
 */
public final class SmtOpsManagerStub {

    private static final String TAG = "SmtOpsManagerStub";

    /**
     * 三星私有的服务名。
     */
    private static final String SERVICE = "smtops";
    /**
     * 三星私有的接口描述符。
     */
    private static final String DESCRIPTOR = "com.android.internal.app.ISmtOpsService";

    private SmtOpsManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            // 非三星 ROM：没有这个服务，正常跳过。
            Log.i(TAG, DESCRIPTOR + " is absent on this ROM, skip");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            AppOpsManagerStub.bindHooks(hooks, interfaceClass, SERVICE, DESCRIPTOR);
            if (hooks.isEmpty()) {
                Log.i(TAG, "no matching smtops methods on this ROM, skip");
                return;
            }
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register smtops hooks", t);
        }
    }
}
