package xin.micro.blackbox.client.hook.proxies.permission;

import android.content.pm.PackageManager;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.AllFilesAccess;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * 权限服务 hooks，走 native binder 拦截。
 *
 * <p>旧实现（VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.permission.PermissionManagerStub}）在 {@code
 * android.permission.IPermissionManager}（服务名 {@code permissionmgr}）上登记了 3 个方法：
 * {@code checkDeviceIdentifierAccess} / {@code checkPermission} / {@code checkUidPermission}。</p>
 *
 * <p><b>逐条核对 rec（AOSP 16）的 {@code IPermissionManager.aidl}：这 3 个方法名在该接口上
 * 全都不存在</b>。实际位置：</p>
 * <ul>
 *   <li>{@code checkDeviceIdentifierAccess(String packageName, String message,
 *       String callingFeatureId, int pid, int uid)} 在
 *       {@code android.permission.ILegacyPermissionManager}（服务名 {@code legacy_permission}，
 *       见 {@code ILegacyPermissionManager.aidl}）与 {@code IDevicePolicyManager} 上；</li>
 *   <li>{@code checkPermission} / {@code checkUidPermission} 在
 *       {@code android.content.pm.IPackageManager}（服务名 {@code package}）上，已由
 *       {@code PackageManagerStub} 以「所有文件访问」放行 hook 登记。</li>
 * </ul>
 *
 * <p>因此本类做两件事：</p>
 * <ol>
 *   <li>保留旧登记：{@code permissionmgr} / {@code IPermissionManager} 上的那 3 个方法名。
 *       在 AOSP 16 上它们是 inert 的（方法名不在接口上，永远不会命中），但 R~S 的
 *       {@code IPermissionManager} 确实带这三个方法，老 ROM 上旧语义仍能生效；</li>
 *   <li>补登记实际接口：{@code legacy_permission} / {@code ILegacyPermissionManager} 上的
 *       {@code checkDeviceIdentifierAccess}，让 AOSP 16 上这一条真正生效（旧语义：换
 *       callingPackage 后问真实服务）。</li>
 * </ol>
 *
 * <p>{@code PackageManagerStub} 已负责 {@code IPackageManager} 的 AllFilesAccess 放行，
 * 这里无需重复。</p>
 */
public final class PermissionManagerStub {
    private static final String TAG = "PermissionManagerStub";
    /** 旧登记的目标（{@code permissionmgr}）。 */
    private static final String DESCRIPTOR = "android.permission.IPermissionManager";
    private static final String SERVICE = "permissionmgr";
    /** checkDeviceIdentifierAccess 在 AOSP 16 上实际所在的接口（{@code legacy_permission}）。 */
    private static final String LEGACY_DESCRIPTOR =
            "android.permission.ILegacyPermissionManager";
    private static final String LEGACY_SERVICE = "legacy_permission";

    private PermissionManagerStub() {
    }

    public static void register() {
        // 1) 旧接口：老 ROM（R~S）仍带这 3 个方法。
        try {
            final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
            if (interfaceClass == null) {
                Log.w(TAG, DESCRIPTOR + " unavailable; legacy permission hooks stay un-installed");
            } else {
                final Map<String, BinderMethodHook> hooks = new HashMap<>();
                hooks.put("checkDeviceIdentifierAccess",
                        new ReplaceCallingPkgHook(SERVICE, "checkDeviceIdentifierAccess"));
                // 旧代码：「所有文件访问」恒授予；其它权限原样透传（不改包名）。
                hooks.put("checkPermission", new AllFilesAccessHook());
                hooks.put("checkUidPermission", new AllFilesAccessHook());
                NativeBinderRegistry.register(
                        new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
            }
        } catch (Throwable t) {
            Log.e(TAG, "unable to register " + DESCRIPTOR + " hooks", t);
        }

        // 2) AOSP 16：checkDeviceIdentifierAccess 已迁到 ILegacyPermissionManager。
        try {
            final Class<?> legacyClass = NativeCalls.interfaceOf(LEGACY_DESCRIPTOR);
            if (legacyClass == null) {
                Log.w(TAG, LEGACY_DESCRIPTOR
                        + " unavailable; device-identifier hook stays un-installed");
                return;
            }
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("checkDeviceIdentifierAccess",
                    new ReplaceCallingPkgHook(LEGACY_SERVICE, "checkDeviceIdentifierAccess"));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(LEGACY_DESCRIPTOR, legacyClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register " + LEGACY_DESCRIPTOR + " hooks", t);
        }
    }

    /** 「所有文件访问」放行：参数里出现 MANAGE_EXTERNAL_STORAGE 时直接给 GRANTED。 */
    static final class AllFilesAccessHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (AllFilesAccess.isSupported()
                    && AllFilesAccess.hasManageExternalStoragePermission(args)) {
                return PackageManager.PERMISSION_GRANTED;
            }
            return null;
        }
    }

    /** 换第一个装着的包名后问真实服务；方法返回 int，始终认领以避免 null 被当成「不拦截」。 */
    static final class ReplaceCallingPkgHook extends BinderMethodHook {
        private final String service;
        private final String method;

        ReplaceCallingPkgHook(String service, String method) {
            this.service = service;
            this.method = method;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceFirstAppPkg(args);
            try {
                return NativeCalls.call(service, method, args);
            } catch (RuntimeException e) {
                throw e;
            } catch (Error e) {
                throw e;
            } catch (Throwable t) {
                throw new RuntimeException(t);
            }
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
