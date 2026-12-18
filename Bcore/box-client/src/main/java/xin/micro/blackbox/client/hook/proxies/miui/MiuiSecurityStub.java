package xin.micro.blackbox.client.hook.proxies.miui;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.HookUtils;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.hook.proxies.ConstantHook;

/**
 * MIUI/HyperOS vendor security service ({@code miui.security.SecurityManager})，走 native binder
 * 拦截。
 *
 * <p>Ported from the upstream snapshot's {@code service/IMiuiSecurityManagerProxy}. The interface
 * class is resolved at runtime from the binder's descriptor; on non-MIUI ROMs the service is absent
 * and registration is skipped silently.</p>
 *
 * <p><b>描述符来源</b>：vendor 接口，不在 AOSP 源码树里。旧代码用
 * {@code miui.security.ISecurityManager$Stub}，所以接口名即 {@code miui.security.ISecurityManager}；
 * 优先用真实 binder 的 {@code getInterfaceDescriptor()} 兜底。</p>
 */
public final class MiuiSecurityStub {
    private static final String TAG = "MiuiSecurityStub";
    /**
     * 兜底描述符。
     */
    private static final String FALLBACK_DESCRIPTOR = "miui.security.ISecurityManager";
    /**
     * ServiceManager 里的名字。
     */
    private static final String SERVICE = "miui.security.SecurityManager";

    private MiuiSecurityStub() {
    }

    public static void register() {
        final String descriptor = HookUtils.resolveDescriptor(TAG, SERVICE, FALLBACK_DESCRIPTOR);
        final Class<?> interfaceClass = NativeCalls.interfaceOf(descriptor);
        if (interfaceClass == null) {
            Log.i(TAG, descriptor + " unavailable; MIUI security hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            // Privacy status
            hooks.put("setAppPrivacyStatus", new ConstantHook(Boolean.TRUE));
            hooks.put("getAppPrivacyStatus", new ConstantHook(0));
            // Permission control
            hooks.put("setAppPermissionControlOpen", new ConstantHook(Boolean.TRUE));
            hooks.put("isAppPermissionControlOpen", new ConstantHook(Boolean.FALSE));
            hooks.put("actuallyCheckPermission", new ConstantHook(0));
            // Wake-up tracking
            hooks.put("setWakeUpTime", new ConstantHook(Boolean.TRUE));
            hooks.put("getWakeUpTime", new ConstantHook(0L));
            hooks.put("setTrackWakeUp", new ConstantHook(Boolean.TRUE));
            hooks.put("isTrackWakeUp", new ConstantHook(Boolean.FALSE));
            // Game mode
            hooks.put("setGameMode", new ConstantHook(Boolean.TRUE));
            hooks.put("isGameMode", new ConstantHook(Boolean.FALSE));
            // Notifications / running control / access control
            hooks.put("pushNewNotification", new ConstantHook(Boolean.TRUE));
            hooks.put("isAllowStartActivity", new ConstantHook(Boolean.TRUE));
            hooks.put("setAppRunningControlEnabled", new ConstantHook(Boolean.TRUE));
            hooks.put("getAppRunningControlEnabled", new ConstantHook(Boolean.FALSE));
            hooks.put("checkAccessControl", new ConstantHook(Boolean.TRUE));
            // Icon cache
            hooks.put("saveIcon", new ConstantHook(Boolean.TRUE));
            hooks.put("getIcon", new ConstantHook(null, true));
            // Device / SMS / user id
            hooks.put("isValidDevice", new ConstantHook(Boolean.TRUE));
            hooks.put("checkSmsBlocked", new ConstantHook(Boolean.FALSE));
            hooks.put("setCurrentUserId", new ConstantHook(Boolean.TRUE));
            hooks.put("getCurrentUserId", new ConstantHook(0));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(descriptor, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register MIUI security hooks", t);
        }
    }

}
