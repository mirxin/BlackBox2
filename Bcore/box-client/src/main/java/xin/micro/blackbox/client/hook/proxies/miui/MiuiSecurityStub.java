package xin.micro.blackbox.client.hook.proxies.miui;

import android.os.IBinder;

import java.lang.reflect.Method;

import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ResultStaticMethodHook;

/**
 * Ported from the upstream snapshot's {@code service/IMiuiSecurityManagerProxy}.
 *
 * <p>{@code miui.security.SecurityManager} is MIUI/HyperOS's vendor security service. It carries
 * app-privacy status, "running control"/access-control decisions, game mode, wake-up tracking and
 * SMS-blocking checks. BlackBox had no vendor hook for it, so a virtual app on a Xiaomi ROM could be
 * blocked or mis-reported by the host's MIUI state. The interfaces are resolved reflectively, so the
 * stub is a silent no-op on non-MIUI devices (where {@code getWho()} returns {@code null} and
 * {@code ClassInvocationStub} skips injection).</p>
 */
public class MiuiSecurityStub extends BinderInvocationStub {

    public static final String TAG = "MiuiSecurityStub";

    private static final String SERVICE_NAME = "miui.security.SecurityManager";

    public MiuiSecurityStub() {
        super(ServiceManager.getService.call(SERVICE_NAME));
    }

    @Override
    protected Object getWho() {
        IBinder binder = ServiceManager.getService.call(SERVICE_NAME);
        if (binder == null) {
            return null;
        }
        try {
            Class<?> stubClass = Class.forName("miui.security.ISecurityManager$Stub");
            Method asInterface = stubClass.getMethod("asInterface", IBinder.class);
            return asInterface.invoke(null, binder);
        } catch (Throwable t) {
            return null;
        }
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(SERVICE_NAME);
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        // Privacy status
        addMethodHook(new ResultStaticMethodHook("setAppPrivacyStatus", true));
        addMethodHook(new ResultStaticMethodHook("getAppPrivacyStatus", 0));
        // Permission control
        addMethodHook(new ResultStaticMethodHook("setAppPermissionControlOpen", true));
        addMethodHook(new ResultStaticMethodHook("isAppPermissionControlOpen", false));
        addMethodHook(new ResultStaticMethodHook("actuallyCheckPermission", 0));
        // Wake-up tracking
        addMethodHook(new ResultStaticMethodHook("setWakeUpTime", true));
        addMethodHook(new ResultStaticMethodHook("getWakeUpTime", 0L));
        addMethodHook(new ResultStaticMethodHook("setTrackWakeUp", true));
        addMethodHook(new ResultStaticMethodHook("isTrackWakeUp", false));
        // Game mode
        addMethodHook(new ResultStaticMethodHook("setGameMode", true));
        addMethodHook(new ResultStaticMethodHook("isGameMode", false));
        // Notifications / running control / access control
        addMethodHook(new ResultStaticMethodHook("pushNewNotification", true));
        addMethodHook(new ResultStaticMethodHook("isAllowStartActivity", true));
        addMethodHook(new ResultStaticMethodHook("setAppRunningControlEnabled", true));
        addMethodHook(new ResultStaticMethodHook("getAppRunningControlEnabled", false));
        addMethodHook(new ResultStaticMethodHook("checkAccessControl", true));
        // Icon cache
        addMethodHook(new ResultStaticMethodHook("saveIcon", true));
        addMethodHook(new ResultStaticMethodHook("getIcon", null));
        // Device / SMS / user id
        addMethodHook(new ResultStaticMethodHook("isValidDevice", true));
        addMethodHook(new ResultStaticMethodHook("checkSmsBlocked", false));
        addMethodHook(new ResultStaticMethodHook("setCurrentUserId", true));
        addMethodHook(new ResultStaticMethodHook("getCurrentUserId", 0));
    }
}
