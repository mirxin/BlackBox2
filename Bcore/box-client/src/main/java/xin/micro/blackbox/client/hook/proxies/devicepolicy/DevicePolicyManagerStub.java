package xin.micro.blackbox.client.hook.proxies.devicepolicy;

import android.content.ComponentName;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.share.process.ProcessCore;

/**
 * Device policy service ({@code device_policy})，走 native binder 拦截。
 *
 * <p>Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.devicepolicy.DevicePolicyManagerStub}.</p>
 *
 * <p>Reports the vapp itself as device/profile owner and rewrites the package for the
 * storage-encryption query.</p>
 */
public final class DevicePolicyManagerStub {
    private static final String TAG = "DevicePolicyManagerStub";
    /** AIDL 的 {@code DESCRIPTOR}。 */
    private static final String DESCRIPTOR = "android.app.admin.IDevicePolicyManager";
    /** ServiceManager 里的名字（{@code Context.DEVICE_POLICY_SERVICE}）。 */
    private static final String SERVICE = "device_policy";

    private DevicePolicyManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; devicepolicy hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            // 这些值必须在 hook 触发时（而非注册时）取：register() 跑在
            // HookManager.init() 里，那时 clientConfig 还没下发、BClient.getVPackageName()
            // 是 null，提前 new ComponentName(null, "") 会在这里直接抛 NPE，导致整个
            // device_policy 的 hook 一个都登记不上。
            hooks.put("getDeviceOwnerComponent", new VirtualPackageComponentHook());
            hooks.put("getStorageEncryptionStatus", new RewriteFirstArgHook());
            // Ported from the upstream snapshot's IDevicePolicyManagerProxy: report the virtual
            // app itself as the owner, so management-aware apps initialise.
            hooks.put("getDeviceOwnerName", new VirtualPackageNameHook());
            hooks.put("getProfileOwnerName", new VirtualPackageNameHook());
            hooks.put("isDeviceProvisioned", new ConstantHook(Boolean.TRUE));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register devicepolicy hooks", t);
        }
    }

    /** {@code getDeviceOwnerComponent} → 访客自己的 {@code ComponentName}（动态取包名）。 */
    static final class VirtualPackageComponentHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            return new ComponentName(BClient.getVPackageName(), "");
        }
    }

    /** {@code getDeviceOwnerName} / {@code getProfileOwnerName} → 访客包名（动态取）。 */
    static final class VirtualPackageNameHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            return BClient.getVPackageName();
        }
    }

    /** 固定返回值；{@code interceptNull} 用于「正确答案就是 null」或 void 方法。 */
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
     * {@code getStorageEncryptionStatus(String callerPackage, int userHandle)}：把第一个参数
     * 换成宿主包名再问真实服务。
     */
    static final class RewriteFirstArgHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0) {
                args[0] = ProcessCore.getInstance().getHostPackageName();
            }
            try {
                return NativeCalls.call(SERVICE, "getStorageEncryptionStatus", args);
            } catch (RuntimeException e) {
                throw e;
            } catch (Error e) {
                throw e;
            } catch (Throwable t) {
                throw new RuntimeException(t);
            }
        }
    }
}
