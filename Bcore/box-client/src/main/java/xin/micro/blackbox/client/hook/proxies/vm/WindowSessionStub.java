package xin.micro.blackbox.client.hook.proxies.vm;

import android.os.Build;
import android.os.IBinder;
import android.util.Log;
import android.view.WindowManager;

import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.AidlParcelCodec;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.HookUtils;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/**
 * 窗口会话（{@code IWindowSession}），走 native binder 拦截。
 *
 * <p>原 BlackBox stub 只改 {@code addToDisplay} / {@code addToDisplayAsUser} 两个入口的包名。
 * Ported from VirtualBox
 * {@code com.fun.vbox.client.hook.proxies.window.session.WindowSessionPatch} /
 * {@code BaseMethodProxy}：现在<b>每个加窗与 relayout 入口</b>都改写
 * {@code LayoutParams.packageName}，并且对 targetSdk ≥ O 的访客把已废弃的悬浮窗类型重映射到
 * {@code TYPE_APPLICATION_OVERLAY}（否则系统直接拒绝该窗口）。</p>
 *
 * <h3>按契约 §7.3：删掉 {@code openSession} 那层包装</h3>
 *
 * <p>旧做法是 hook {@code IWindowManager.openSession}，把返回的 session binder 包一层
 * {@code java.lang.reflect.Proxy} 再交回 {@code WindowManagerGlobal}。新做法<b>删掉那层包装</b>：
 * session binder 的每笔事务都经过同一个 {@code IPCThreadState::transact} 入口，只要登记描述符
 * {@code android.view.IWindowSession} 就能拦到，不需要包装对象 ——
 * 于是 {@code WindowManagerStub} 整个类也随之删除（它剩下的 hook 全是死的，见该类删除说明）。</p>
 *
 * <h3>为什么必须自己再发一次事务</h3>
 *
 * <p>native 拦截未认领时转发的是<b>调用方的原始 Parcel</b>，{@code beforeHook} 拿到的
 * {@code Object[]} 只是解码副本 —— 改 {@code LayoutParams} 不会影响转发（契约 §1）。所以每条
 * hook 都是「改副本 → 带着副本向<b>真实</b> session binder 再发一次 → 把结果与 out 参数写成
 * 本次事务的 reply」。重入是安全的：{@code binder_hook.c} 的同接口重入闸门在同一线程里看到
 * 「该描述符正在处理中」时直通系统服务。</p>
 *
 * <p>真实 session binder 从 {@code android.view.WindowManagerGlobal.sWindowSession} 取：
 * 那是本进程 {@code ViewRootImpl} 正在用的那个 {@code Stub$Proxy}，而我们<b>不再</b>替换它
 * （契约 §8.6）。取不到就返回 null 让 native 原样转发 —— 少一个 hook 可以接受，
 * 把参数读错绝不可以。</p>
 *
 * <h3>out 参数：按平台实际的方法签名选方向表（系统升级会改 AIDL 签名）</h3>
 *
 * <p>{@code IWindowSession} 的签名在各 Android 版本之间一直在变，<b>不能按某一个版本写死</b>。
 * 关键差异（AOSP android12 ~ android17 QPR2 逐版本核对过）：</p>
 *
 * <pre>
 *              addToDisplay*              relayout                    grantInputChannel
 * 12           5 IN + 3 OUT               7 IN + 6 OUT                7 IN + 1 OUT
 * 13           5~6 IN + 3 OUT             6 IN + 6 OUT                9 IN + 1 OUT
 * 14 ~ 16      5~6 IN + 5 OUT             8 IN + 6 OUT                11 IN + 1 OUT
 * 15 / 16      同 14                        8 IN + 1 OUT(out Result)   同 14
 * 16 QPR1+     5~6 IN + 2 OUT             8 IN + 2 OUT                同 14
 * 16 QPR2      同 QPR1                    同 QPR1                     11 IN（返回值是 InputChannel）
 * 17           addWindowResult 作返回值    in SurfaceControl + 1 OUT   WindowInputChannelParams 单参
 * </pre>
 *
 * <p>方向表长度必须等于 {@code IWindowSession} 上该方法的实际参数个数（{@link #addHook} 按
 * {@link Method#getParameterTypes()} 选表）。<b>对不上时绝不能退化成「全部 IN」</b>：OUT 参数被
 * 当成 IN 去读，而 {@code Parcel} 越界读返回 0 且不推进指针，「读到末尾」校验会被误判成功，
 * 交给 hook 的是一组 null out 对象 —— hook 带着它代问真实服务会先真的加一次窗口，失败后再退回
 * native 转发原始事务 → 第二次 {@code addToDisplayAsUser} 命中 {@code ADD_DUPLICATE_ADD}
 * （「window ... has already been added」的 BadTokenException，Android 16 QPR2 真实踩过）。</p>
 *
 * <p>{@code relayout} 在 16 QPR1+ 与 17 上都是 10 参，按 {@code WindowRelayoutResult} 的位置区分
 * （倒数第二 = 后面还有 out SurfaceControl；最后 = 前面多了 in SurfaceControl）。</p>
 *
 * <p>写 reply 时少写一个 out 参数会直接把客户端的 Parcel 读坏 —— 两者都必须按声明逐位写全。</p>
 *
 * <h3>相对旧实现删掉的方法（AOSP 16 AIDL 为准）</h3>
 *
 * <p>旧的 {@code WindowParamsMethodHook} 里挂了 {@code add} / {@code addWithoutInputChannel} 两条，
 * 它们<b>不在</b> 16 的 {@code IWindowSession.aidl} 里：AOSP 早年的
 * {@code add(window, attrs, viewVisibility, out InputChannel)} 在引入 BLAST / insets 状态机后被
 * {@code addToDisplay} / {@code addToDisplayAsUser} / {@code addToDisplayWithoutInputChannel} 取代，
 * {@code addWithoutInputChannel} 则被 {@code addToDisplayWithoutInputChannel} 取代。
 * 旧 hook 在 16 上本来就是永不匹配的死项，删掉、由三个新入口覆盖同一意图。</p>
 */
public final class WindowSessionStub {
    public static final String TAG = "WindowSessionStub";

    /**
     * AIDL 的 {@code DESCRIPTOR}，逐字抄自 IWindowSession.aidl。
     */
    private static final String DESCRIPTOR = "android.view.IWindowSession";

    private WindowSessionStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; window session hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            final Map<String, int[]> outParams = new HashMap<>();
            addHook(interfaceClass, hooks, outParams, "addToDisplay");
            addHook(interfaceClass, hooks, outParams, "addToDisplayAsUser");
            addHook(interfaceClass, hooks, outParams, "addToDisplayWithoutInputChannel");
            addHook(interfaceClass, hooks, outParams, "relayout");
            addHook(interfaceClass, hooks, outParams, "grantInputChannel");

            NativeBinderRegistry.register(new NativeBinderRegistry.Interface(
                    DESCRIPTOR, interfaceClass, hooks, outParams));
        } catch (Throwable t) {
            // 注册期异常在 HookManager.init() 的早期路径上，抛出去会打断后面所有服务。
            Log.e(TAG, "unable to register window session hooks", t);
        }
    }

    /**
     * 按当前平台 {@code IWindowSession} 上该方法的**实际参数个数**挑对应的方向表。
     *
     * <p>系统升级会改 AIDL 签名（例如 Android 16 QPR2 把 {@code addToDisplayAsUser} 从 11 参
     * 压成 6 IN + 2 OUT，把 {@code relayout} 改成 8 IN + 2 OUT、{@code grantInputChannel} 改成
     * 11 IN 并改为返回值）。方向表长度对不上时绝不能硬解码：OUT 参数会被当成 IN 去读，而
     * {@code Parcel} 越界读返回 0 且不推进指针，末尾校验会被误判成功，提交给 hook 的是一组
     * null 的 out 对象；hook 带着它代问真实服务就会先真的加一次窗口，失败后再退回转发 → 第二次
     * {@code addToDisplayAsUser} 命中 {@code ADD_DUPLICATE_ADD}，就是
     * 「window ... has already been added」的 BadTokenException。</p>
     *
     * <p>不认识的参数个数直接不登记这个方法的 hook（宁可少一个 hook，也绝不把参数读错）。</p>
     */
    private static void addHook(Class<?> interfaceClass, Map<String, BinderMethodHook> hooks,
                                Map<String, int[]> outParams, String methodName) {
        final Method method = HookUtils.findMethod(interfaceClass, methodName);
        if (method == null) {
            // 这个平台没有这个方法：不登记。
            Log.w(TAG, DESCRIPTOR + " has no " + methodName + "; hook stays un-installed");
            return;
        }
        final int[] directions = directionsOf(methodName, method.getParameterTypes());
        if (directions == null) {
            Log.w(TAG, "unknown parameter layout for " + methodName + "("
                    + method.getParameterCount() + " params); hook stays un-installed");
            return;
        }
        hooks.put(methodName, new WindowParamsHook(methodName));
        outParams.put(methodName, directions);
    }

    /**
     * 各版本 {@code IWindowSession.aidl} 的参数布局，逐条对照 AOSP android12 ~ android17 QPR2
     * 的声明整理。既看参数个数，也看关键位置的参数类型 —— {@code relayout} 在 16 QPR1+ 与 17
     * 上都是 10 参，但一个是 8 IN + 2 OUT（out 参数是 WindowRelayoutResult、SurfaceControl），
     * 另一个是 9 IN + 1 OUT（多了 {@code in SurfaceControl}）。
     */
    private static int[] directionsOf(String methodName, Class<?>[] types) {
        final int count = types.length;
        switch (methodName) {
            case "addToDisplay":
                if (count == 8) return inOut(5, 3);   // 12 / 13
                if (count == 10) return inOut(5, 5);  // 14 ~ 16
                if (count == 7) return inOut(5, 2);   // 16 QPR1+
                if (count == 5) return inOut(5, 0);   // 17 QPR2（返回值即 AddWindowResult）
                return null;
            case "addToDisplayAsUser":
                if (count == 9) return inOut(6, 3);   // 12 / 13
                if (count == 11) return inOut(6, 5);  // 14 ~ 16
                if (count == 8) return inOut(6, 2);   // 16 QPR1+
                if (count == 6) return inOut(6, 0);   // 17 QPR2
                return null;
            case "addToDisplayWithoutInputChannel":
                if (count == 5) return inOut(4, 1);   // 12 / 13 / 16 QPR1+
                if (count == 7) return inOut(4, 3);   // 14 ~ 16
                return null;
            case "relayout":
                if (count == 13) return inOut(7, 6);  // 12
                if (count == 12) return inOut(6, 6);  // 13
                if (count == 14) return inOut(8, 6);  // 14
                if (count == 9) return inOut(8, 1);   // 15 / 16
                if (count == 10) {
                    // 16 QPR1+：... out RelayoutResult, out SurfaceControl（8 IN + 2 OUT）
                    // 17：... in SurfaceControl, out RelayoutResult（9 IN + 1 OUT）
                    // 判据是 WindowRelayoutResult 的位置：倒数第二个 → 后面还有一个 out。
                    for (int i = count - 1; i >= 0; i--) {
                        if ("android.view.WindowRelayoutResult".equals(types[i].getName())) {
                            return i == count - 2 ? inOut(8, 2) : inOut(9, 1);
                        }
                    }
                    return null;
                }
                return null;
            case "grantInputChannel":
                if (count == 8) return inOut(7, 1);   // 12
                if (count == 10) return inOut(9, 1);  // 13
                if (count == 12) return inOut(11, 1); // 14 ~ 16
                if (count == 11) return inOut(11, 0); // 16 QPR2（返回值即 InputChannel）
                if (count == 1) return inOut(1, 0);   // 17
                return null;
            default:
                return null;
        }
    }

    private static int[] inOut(int inCount, int outCount) {
        final int[] directions = new int[inCount + outCount];
        for (int i = 0; i < directions.length; i++) {
            directions[i] = i < inCount ? AidlParcelCodec.DIR_IN : AidlParcelCodec.DIR_OUT;
        }
        return directions;
    }

    private static void rewriteParams(WindowManager.LayoutParams attrs) {
        attrs.packageName = ClientCore.getInstance().getHostPackageName();

        boolean drawOverlays = false;
        switch (attrs.type) {
            case WindowManager.LayoutParams.TYPE_PHONE:
            case WindowManager.LayoutParams.TYPE_PRIORITY_PHONE:
            case WindowManager.LayoutParams.TYPE_SYSTEM_ALERT:
            case WindowManager.LayoutParams.TYPE_SYSTEM_ERROR:
            case WindowManager.LayoutParams.TYPE_SYSTEM_OVERLAY:
            case WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY:
                drawOverlays = true;
                break;
            default:
                break;
        }
        if (drawOverlays && Build.VERSION.SDK_INT >= Build.VERSION_CODES.O
                && vAppTargetSdk() >= Build.VERSION_CODES.O) {
            attrs.type = WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY;
        }
    }

    private static int vAppTargetSdk() {
        try {
            final android.app.Application application = BClient.getApplication();
            if (application != null && application.getApplicationInfo() != null) {
                return application.getApplicationInfo().targetSdkVersion;
            }
        } catch (Throwable ignored) {
            // fall through
        }
        return Build.VERSION_CODES.O;
    }

    /**
     * 真实 session binder（{@code WindowManagerGlobal.sWindowSession}）。
     *
     * <p>那是本进程 {@code ViewRootImpl} 正在使用的 {@code IWindowSession} —— 我们不替换它，
     * 只借它把「改写后的参数」再发一次。字段是 {@code private static IWindowSession}，@hide 类
     * 的私有静态字段在 {@code BlackBoxCore.doAttachBaseContext()} 放开 hidden API 之后可读。</p>
     *
     * <p>每次现读、不缓存：session 在进程生命周期内可能被重建，缓存一个旧 binder 会让改写后的
     * 事务打到一个已死的对象上。</p>
     */
    private static IBinder realSession() {
        try {
            final Object session = windowSessionField().get(null);
            if (session == null) {
                return null;
            }
            final IBinder binder = ((android.os.IInterface) session).asBinder();
            if (binder == null || !binder.isBinderAlive()) {
                return null;
            }
            return binder;
        } catch (Throwable t) {
            Log.w(TAG, "unable to read WindowManagerGlobal.sWindowSession", t);
            return null;
        }
    }

    private static Field windowSessionField() throws Exception {
        final Field field = Class.forName("android.view.WindowManagerGlobal")
                .getDeclaredField("sWindowSession");
        field.setAccessible(true);
        return field;
    }

    /**
     * VirtualBox {@code BaseMethodProxy} 的等价物：改写 {@code LayoutParams} 后再问真实 session。
     *
     * <p><b>out 参数为什么能「透过」这次嵌套调用生效</b>：{@code NativeCalls.callOn} 走的是真实的
     * {@code $Stub$Proxy}，它按 AIDL 生成的代码重新编码事务，并把 reply 里的 out 参数
     * <b>写回我们传进去的那些对象</b>（{@code InputChannel.readFromParcel} /
     * {@code InsetsState.readFromParcel} / {@code reply.readTypedArray(activeControls, ...)}）。
     * 解码时 {@code AidlParcelCodec} 已经为每个 out 参数造好了同类型的空对象（数组则按 data 里的
     * 长度分配），所以嵌套调用之后 {@code args} 里就是<b>真实值</b>，再由
     * {@code AidlParcelCodec.writeResult} 按方向表写进本次事务的 reply。</p>
     */
    static final class WindowParamsHook extends BinderMethodHook {

        private final String methodName;

        /**
         * 「嵌套调用成功且返回 null」的标记 —— 只有 {@code void} 的 {@code grantInputChannel} 会置位。
         *
         * <p>{@code beforeHook} 与 {@code returnsNullResult()} 在
         * {@code NativeBinderRegistry.Interface#dispatch} 里<b>同线程紧邻调用</b>，所以
         * {@link ThreadLocal} 传状态成立。不返回非 null 的路径<b>不会</b>置位，因此不需要在两条
         * 路径上都清理；置位的那条必然被 {@code returnsNullResult()} 读到并 {@code remove()}，
         * 不会随 binder 线程池复用而残留（与 PackageManagerStub 的写法保持一致）。</p>
         */
        private final ThreadLocal<Boolean> forwarded = new ThreadLocal<>();

        WindowParamsHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null) {
                for (Object arg : args) {
                    if (arg instanceof WindowManager.LayoutParams) {
                        rewriteParams((WindowManager.LayoutParams) arg);
                    }
                }
            }
            final IBinder session = realSession();
            if (session == null) {
                // 拿不到真实 session：交还 native 原样转发（少一个 hook 可以接受）。
                return null;
            }
            try {
                final Object result = NativeCalls.callOn(session, methodName, args);
                if (result != null) {
                    // 非 void 的正常返回值：直接截断，未登记标记。
                    return result;
                }
                // 只可能是 void 的 grantInputChannel 成功。标记留给 returnsNullResult()。
                forwarded.set(Boolean.TRUE);
                return null;
            } catch (Throwable t) {
                // 绝不能在这里返回 null：null 的含义是「不拦截，交回 native 原样转发」。
                // 而这里已经向真实 session 发过事务了 —— addToDisplay* 在 WMS 里已经加了
                // 窗口（窗口表里有这条 client），若再转发一次原始事务，第二次会命中
                // ADD_DUPLICATE_ADD，抛「window ... has already been added」把访客弄崩。
                // 抛出去让 dispatch 按 AIDL 约定把异常写进 reply，事务就此结束、不重发。
                Log.w(TAG, "nested real call " + methodName + " failed", t);
                throw new RuntimeException(methodName + " failed", t);
            }
        }

        @Override
        protected boolean returnsNullResult() {
            final boolean handled = Boolean.TRUE.equals(forwarded.get());
            forwarded.remove();
            // 只有「声明返回 void」的方法才允许「null 即已处理」。
            return handled && "grantInputChannel".equals(methodName);
        }
    }
}
