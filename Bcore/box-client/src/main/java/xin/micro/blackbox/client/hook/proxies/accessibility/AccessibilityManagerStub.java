package xin.micro.blackbox.client.hook.proxies.accessibility;

import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.server.user.BUserHandle;

/**
 * 无障碍服务（{@code IAccessibilityManager}）的 userId 归一，走 native binder 拦截。
 *
 * <p>原实现是 {@code BinderInvocationStub}：把 {@code java.lang.reflect.Proxy} 塞进
 * {@code ServiceManager.sCache}。迁移后不再改动任何缓存 / 单例字段，调用在
 * {@code IPCThreadState::transact} 上被拦下后就地处理。</p>
 *
 * <h3>hook 语义（与旧实现逐条对应）</h3>
 *
 * <p>旧实现的 {@code ReplaceUserId} 把<b>最后一个</b> {@code Integer} 参数换成「访客应用所在的
 * Android 用户 id」。访客进程跑在宿主 uid 下，但传下去的是它自己的 userId（多用户/Rom 上可能
 * 不是 0），无障碍服务用这个 userId 做 {@code checkCallingOrSelfPermission} 与列表过滤，
 * 传错会查不到自己已启用的无障碍服务。这里保留「最后一个 int」的判据 ——
 * {@code IAccessibilityManager} 这批方法的 userId 都排在最后一位。</p>
 *
 * <p>native 拦截不能「改参数后放行」（转发送出的是调用方原始 Parcel），所以每条 hook 都是
 * 「改写 {@code args} 副本 → 自己问一次真实服务 → 把答案当本次事务的返回值」。
 * {@code binder_hook.c} 的同接口重入闸门保证这次嵌套调用直通系统服务，不会递归回本表。</p>
 *
 * <p>返回 {@code void} 的方法（{@code interrupt} / {@code sendAccessibilityEvent}）必须声明
 * {@link #returnsNullResult()}，否则「真实调用返回 null」会被判成「不拦截」而退回
 * 带原始参数的转发，userId 改写等于没做（契约 §6.1）。</p>
 */
public final class AccessibilityManagerStub {
    private static final String TAG = "AccessibilityManagerStub";

    /**
     * AIDL 的 {@code DESCRIPTOR}，逐字抄自 IAccessibilityManager.aidl。
     */
    private static final String DESCRIPTOR = "android.view.accessibility.IAccessibilityManager";

    /**
     * {@code ServiceManager} 里的名字。
     */
    private static final String SERVICE = Context.ACCESSIBILITY_SERVICE;

    private AccessibilityManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; accessibility hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("interrupt", new ReplaceLastUserIdHook("interrupt"));
            hooks.put("sendAccessibilityEvent", new ReplaceLastUserIdHook("sendAccessibilityEvent"));
            hooks.put("addClient", new ReplaceLastUserIdHook("addClient"));
            hooks.put("getInstalledAccessibilityServiceList",
                    new ReplaceLastUserIdHook("getInstalledAccessibilityServiceList"));
            hooks.put("getEnabledAccessibilityServiceList",
                    new ReplaceLastUserIdHook("getEnabledAccessibilityServiceList"));
            hooks.put("addAccessibilityInteractionConnection",
                    new ReplaceLastUserIdHook("addAccessibilityInteractionConnection"));
            hooks.put("getWindowToken", new ReplaceLastUserIdHook("getWindowToken"));

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // 注册期异常在 HookManager.init() 的早期路径上，抛出去会打断后面所有服务。
            Log.e(TAG, "unable to register accessibility hooks", t);
        }
    }

    private static int lastIntIndex(Object[] args) {
        if (args == null) {
            return -1;
        }
        for (int i = args.length - 1; i >= 0; i--) {
            if (args[i] instanceof Integer) {
                return i;
            }
        }
        return -1;
    }

    /**
     * 访客应用所在的 Android 用户 id；取不到返回 -1（保持原参数）。
     */
    private static int virtualUserId() {
        try {
            final ApplicationInfo info = ClientCore.getInstance().getContext()
                    .getApplicationInfo();
            return info == null ? -1 : BUserHandle.getUserId(info.uid);
        } catch (Throwable t) {
            return -1;
        }
    }

    /**
     * 「把最后一个 int 参数（userId）换成访客应用所在的用户」再问真实服务。
     */
    static final class ReplaceLastUserIdHook extends BinderMethodHook {

        private final String methodName;

        ReplaceLastUserIdHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            final int index = lastIntIndex(args);
            if (index >= 0) {
                final int userId = virtualUserId();
                if (userId >= 0) {
                    args[index] = userId;
                }
            }
            return NativeCalls.callQuietly(SERVICE, methodName, args);
        }

        /**
         * 一律声明「null 也算已处理」：这一族里有 {@code void} 方法（{@code interrupt} /
         * {@code sendAccessibilityEvent}），也有真实服务可能回答 null 的查询。
         * 不声明的话 {@code dispatch} 会把它判成「不认领」并退回带<b>访客 userId</b> 的原始转发，
         * 改写白做（契约 §6.1）。
         */
        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
