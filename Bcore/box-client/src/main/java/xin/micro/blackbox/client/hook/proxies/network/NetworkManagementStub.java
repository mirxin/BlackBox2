package xin.micro.blackbox.client.hook.proxies.network;

import android.os.Process;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.server.user.BUserHandle;

/**
 * 网络管理服务（{@code INetworkManagementService}）的 uid 还原，走 native binder 拦截。
 *
 * <p>Ported from VirtualBox
 * {@code com.fun.vbox.client.hook.proxies.network.NetworkManagementStub}. 原实现是
 * {@code BinderInvocationStub}：把 {@code java.lang.reflect.Proxy} 塞进
 * {@code ServiceManager.sCache}。迁移后不再改任何缓存，事务在
 * {@code IPCThreadState::transact} 上被拦下后就地完成。</p>
 *
 * <h3>语义</h3>
 *
 * <p>{@code netd} 这一侧只认识宿主 uid：访客把虚拟 uid（{@code BClient.getVuid()}）传下去，
 * 会让量控 / 明文策略落到一个「本进程并不属于」的 uid 上 —— 要么静默无效，要么被
 * {@code netd} 的权限检查拒掉。这里把第 0 位的 uid 换回 {@code Process.myUid()} 再问真实服务。</p>
 *
 * <h3>相对旧实现改名 / 删除的方法（AOSP 16 AIDL 为准）</h3>
 *
 * <ul>
 *   <li>{@code setUidMeteredNetworkBlacklist} → {@code setUidOnMeteredNetworkDenylist}，
 *       {@code setUidMeteredNetworkWhitelist} → {@code setUidOnMeteredNetworkAllowlist}：
 *       Android 11 起 {@code blacklist/whitelist} 在 AIDL 上被整体改名（见
 *       {@code frameworks/base/core/java/android/os/INetworkManagementService.aidl:278-279}）。
 *       语义不变，登记新名字。</li>
 *   <li>{@code getNetworkStatsUidDetail}：AOSP 16 的
 *       {@code INetworkManagementService.aidl} 里<b>没有</b>这个方法（只剩
 *       {@code getNetworkStatsTethering(int how)}），uid 级统计已经走
 *       {@code NetworkStatsService} 自己的入口。没有对应物，直接删除、不伪造。</li>
 * </ul>
 */
public final class NetworkManagementStub {
    private static final String TAG = "NetworkManagementStub";

    /**
     * AIDL 的 {@code DESCRIPTOR}，逐字抄自 INetworkManagementService.aidl。
     */
    private static final String DESCRIPTOR = "android.os.INetworkManagementService";

    private static final String SERVICE = "network_management";

    private NetworkManagementStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; network_management hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            // uid 都在第 0 位（AIDL 声明逐条核对过）。
            hooks.put("setUidCleartextNetworkPolicy", new ReplaceUidHook("setUidCleartextNetworkPolicy"));
            hooks.put("setUidOnMeteredNetworkDenylist",
                    new ReplaceUidHook("setUidOnMeteredNetworkDenylist"));
            hooks.put("setUidOnMeteredNetworkAllowlist",
                    new ReplaceUidHook("setUidOnMeteredNetworkAllowlist"));

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register network_management hooks", t);
        }
    }

    /**
     * 把第 0 位的虚拟 uid 换回宿主 uid，再问真实服务。
     *
     * <p>native 拦截不能「改 {@code args} 后放行」（转发送出的是调用方的原始 Parcel），所以必须
     * 自己带着改写后的参数再调一次；{@code binder_hook.c} 的同接口重入闸门保证这次嵌套调用
     * 直通系统服务（契约 §1）。</p>
     *
     * <p>这三个方法都返回 {@code void}，截断型 hook 必须声明
     * {@link #returnsNullResult()}：真实调用成功时返回 null，不声明就会被判成「不拦截」并退回
     * 带原始 uid 的转发（契约 §6.1）。</p>
     */
    static final class ReplaceUidHook extends BinderMethodHook {

        private final String methodName;

        ReplaceUidHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof Integer) {
                final int uid = (Integer) args[0];
                if (uid == BClient.getVuid() || uid == BUserHandle.getAppId(Process.myUid())) {
                    args[0] = Process.myUid();
                }
            }
            return NativeCalls.callQuietly(SERVICE, methodName, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
