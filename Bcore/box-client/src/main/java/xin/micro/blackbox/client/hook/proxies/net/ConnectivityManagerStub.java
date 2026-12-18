package xin.micro.blackbox.client.hook.proxies.net;

import android.content.Context;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * 连接服务（{@code IConnectivityManager}）的 callingPackage 还原，走 native binder 拦截。
 *
 * <p>原实现是 {@code BinderInvocationStub} + 一段「整个接口统一改参数」的
 * {@code invoke()}（{@link MethodParameterUtils#replaceGuestCallingPackage(Object[])}）。
 * 新模型下<b>没有</b>「全接口默认 hook」：未认领的事务由 native 原样转发，转发出去的是调用方
 * 的<b>原始 Parcel</b>，Java 侧解码出来的 {@code args} 只是副本 —— 改它不会生效
 * （契约 §1 / §6.2）。所以这里按契约 §6.2 的做法：<b>为每个带 callingPackage 的方法登记一条
 * hook</b>，由 hook 带着改写后的参数自己问一次真实服务，把答案作为本次事务的返回值。</p>
 *
 * <h3>为什么必须逐方法列出</h3>
 *
 * <p>Android 用 {@code (Binder.getCallingUid(), callingPackage)} 共同标识调用方。黑盒里 uid 是
 * 宿主的，而访客传进来的包名是它自己的，{@code ConnectivityService} 会抛
 * {@code SecurityException: Package xxx does not belong to uid yyy}。旧代码在
 * {@code listenForNetwork} / {@code getNetworkCapabilities} / {@code requestNetwork} 三条里还原
 * 包名，其余（{@code registerNetworkCallback} 等）漏了 —— 那几条恰恰是应用判断「当前有没有网」
 * 的入口，一抛异常应用就认为永远无网。这里的登记范围覆盖
 * {@code packages/modules/Connectivity/framework/src/android/net/IConnectivityManager.aidl}
 * 中<b>全部</b>带 {@code callingPackageName} 的方法。</p>
 *
 * <h3>相对旧实现删掉的 hook（AOSP 16 上已不存在）</h3>
 *
 * <ul>
 *   <li>{@code registerNetworkCallback} / {@code sendRequestForNetwork}：这两个名字<b>不在</b>
 *       {@code IConnectivityManager.aidl} 里 —— 它们是 {@code ConnectivityManager} 自己的
 *       Java 方法，最终落到 {@code listenForNetwork} / {@code requestNetwork} 两个 AIDL 入口。
 *       旧 hook 在旧版本上也只是「同名但永不匹配」，迁移后由这两个入口的 hook 覆盖。</li>
 *   <li>{@code isTetheringSupported}：AOSP 16 已从 {@code IConnectivityManager} 挪到
 *       {@code android.net.ITetheringConnector#isTetheringSupported(callerPkg, attrTag, ...)}
 *       （{@code ConnectivityManager.isTetheringSupported()} 现在转发给
 *       {@code getTetheringManager()}）。这个接口的归属已经换了，不在这里伪造。</li>
 * </ul>
 */
public final class ConnectivityManagerStub {
    private static final String TAG = "ConnectivityManagerStub";

    /**
     * AIDL 的 {@code DESCRIPTOR}，逐字抄自 IConnectivityManager.aidl。
     */
    private static final String DESCRIPTOR = "android.net.IConnectivityManager";

    /**
     * {@code ServiceManager} 里的名字。
     */
    private static final String SERVICE = Context.CONNECTIVITY_SERVICE;

    private ConnectivityManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; connectivity hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            add(hooks, "getDefaultNetworkCapabilitiesForUser");
            add(hooks, "getNetworkCapabilities");
            add(hooks, "requestRouteToHostAddress");
            add(hooks, "requestNetwork");
            add(hooks, "pendingRequestForNetwork");
            add(hooks, "listenForNetwork");
            add(hooks, "pendingListenForNetwork");
            add(hooks, "registerConnectivityDiagnosticsCallback");

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // 注册期异常在 HookManager.init() 的早期路径上，抛出去会连带让后面所有服务没有 hook。
            Log.e(TAG, "unable to register connectivity hooks", t);
        }
    }

    private static void add(Map<String, BinderMethodHook> hooks, String methodName) {
        hooks.put(methodName, new RewriteCallingPackageHook(methodName));
    }

    /**
     * 把参数里「恰好等于访客包名」的 String 换成宿主包名，再问真实服务。
     *
     * <p>用 {@link MethodParameterUtils#replaceGuestCallingPackage(Object[])} 而不是
     * {@code replaceFirstAppPkg}：后者会把 callingAttributionTag / callingFeatureId 这类
     * 「同类型但语义不同」的参数也误改，而这些方法的最后一个 String 恰恰是 attributionTag。</p>
     *
     * <p>旧 hook 里那句 {@code Binder.clearCallingIdentity()} 不保留：那是
     * reflect.Proxy 时代的写法，在 native 拦截下这段代码跑在<b>调用方自己的线程</b>上，
     * {@code transact} 的调用者身份本来就是这个进程，清除/恢复没有意义。</p>
     */
    static final class RewriteCallingPackageHook extends BinderMethodHook {

        private final String methodName;

        RewriteCallingPackageHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceGuestCallingPackage(args);
            return NativeCalls.callQuietly(SERVICE, methodName, args);
        }

        /**
         * 真实服务在「包名已改成宿主包名」后仍可能返回 null（例如没有活动网络）。
         *
         * <p>不声明这一条的话，{@code dispatch} 会把「返回 null」判成「hook 没认领」，
         * 于是原样转发<b>调用方的原始参数</b>（访客包名）—— 改写白做，还会重新触发
         * {@code SecurityException}（契约 §6.1 的反向条款）。</p>
         */
        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
