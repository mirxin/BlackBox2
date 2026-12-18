package xin.micro.blackbox.client.hook.proxies.session;

import android.content.Context;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/**
 * 媒体会话服务（{@code ISessionManager}），走 native binder 拦截。
 *
 * <p>Ported from VirtualBox
 * {@code com.fun.vbox.client.hook.proxies.media.session.SessionManagerStub}：原 BlackBox stub
 * 只改写 {@code createSession} 收到的包名；VirtualBox 另外把返回的 {@code ISession} 与它的
 * {@code ISessionController} 各包一层 {@code java.lang.reflect.Proxy}，好让
 * {@code adjustVolume} / {@code setVolumeTo} 也记在宿主包名上。</p>
 *
 * <h3>按契约 §7.3：删掉那两层 Proxy 包装</h3>
 *
 * <p>新做法<b>直接登记</b>描述符 {@code android.media.session.ISessionManager}：任何 session
 * binder 的调用都经过同一个 {@code IPCThreadState::transact} 入口，不需要包装对象。
 * 这同时消除了 reflect.Proxy 流到 JNI 的风险（{@code AGENTS_MEMORY} §3.3 的 CheckJNI abort）。</p>
 *
 * <h3>为什么不登记 {@code ISessionController}（旧 Proxy 的第二个用途）</h3>
 *
 * <p>旧代码包 controller 的 Proxy 只为把 {@code adjustVolume} / {@code setVolumeTo} 的
 * {@code packageName} / {@code opPackageName} 换成宿主包名。这一条在 native 拦截下<b>做不到</b>，
 * 而且不需要伪造：</p>
 *
 * <ol>
 *   <li>这两个方法的<b>目标 binder 是调用方手里那个 controller</b>
 *       （{@code MediaController.getSessionToken()} 一路传下来的 {@code IInterface}），
 *       不是命名服务 —— {@code NativeCalls} 只能按服务名 / 已知 binder 代问，拿不到它。
 *       而 native 未认领时转发的又是调用方的<b>原始 Parcel</b>（契约 §1），
 *       改写后的 {@code args} 到不了真实 controller。所以「改写 + 转发」这条路整个不存在。</li>
 *   <li>那「本地截断」呢？也不该做：真实服务在宿主 uid + 访客包名下会走
 *       {@code AppOpsService.startOperationUnchecked} → {@code verifyAndGetBypass}，
 *       包名对不上时抛 {@code SecurityException}，被就地捕获后返回
 *       {@code MODE_ERRORED} → {@code AudioService.checkNoteAppOp} 为 false →
 *       {@code adjustStreamVolume} <b>静默 return</b>。也就是说原地转发与本地截断对
 *       <b>本地播放</b>会话是等价的（都是「音量键无动作，不抛异常」）；
 *       而对<b>远端播放</b>（{@code VolumeProvider}）会话，转发还能真正生效，
 *       本地截断反而把它也吞掉。</li>
 * </ol>
 *
 * <p>结论：不登记 {@code ISessionController}，让未认领的事务原样转发 —— 行为不劣于旧实现，
 * 且不引入「以为改了其实没改」的假 hook。<b>ISession</b> 同样不登记：旧代码在它上面没有任何
 * hook，只包了一层透明 Proxy。</p>
 */
public final class MediaSessionManagerStub {

    public static final String TAG = "MediaSessionManagerStub";

    /**
     * AIDL 的 {@code DESCRIPTOR}，逐字抄自 ISessionManager.aidl。
     */
    private static final String DESCRIPTOR = "android.media.session.ISessionManager";

    /**
     * {@code ServiceManager} 里的名字。
     */
    private static final String SERVICE = Context.MEDIA_SESSION_SERVICE;

    private MediaSessionManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; media session hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("createSession", new CreateSessionHook());

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // 注册期异常在 HookManager.init() 的早期路径上，抛出去会打断后面所有服务。
            Log.e(TAG, "unable to register media session hooks", t);
        }
    }

    /**
     * {@code createSession(String packageName, in ISessionCallback sessionCb, String tag,
     * in Bundle sessionInfo, int userId)}：把第 0 位的包名换成宿主包名。
     *
     * <p>只换第 0 位而不是「扫描所有 String」：第 2 位是 {@code tag}，应用可以自由设定，
     * 扫全部会把恰好等于某个虚拟包名的 tag 也改掉。</p>
     */
    static final class CreateSessionHook extends BinderMethodHook {
        private static final String METHOD = "createSession";

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof String) {
                args[0] = ClientCore.getInstance().getHostPackageName();
            }
            return NativeCalls.callQuietly(SERVICE, METHOD, args);
        }

        /**
         * {@code createSession} 返回 {@code ISession}，失败时为 null。改写必须生效，所以
         * null 也要认领（契约 §6.1 反向条款）—— 否则 {@code dispatch} 会把它判成「不认领」
         * 并退回带访客包名的原始转发。
         */
        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
