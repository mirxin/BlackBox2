package xin.micro.blackbox.client.hook.proxies.vm;

import android.os.Build;
import android.os.IInterface;
import android.view.WindowManager;

import java.lang.reflect.Method;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.StaticMethodHook;
import xin.micro.blackbox.share.process.ProcessCore;

/**
 * Window session ({@code IWindowSession}).
 *
 * <p>Original BlackBox stub only rewrote the package name for {@code addToDisplay} /
 * {@code addToDisplayAsUser}. Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.window.session.WindowSessionPatch} / {@code BaseMethodProxy}:
 * every window-adding and relayout entry point now rewrites {@code LayoutParams.packageName} and,
 * for apps targeting Android O or above, remaps deprecated overlay window types to
 * {@code TYPE_APPLICATION_OVERLAY} (otherwise the system rejects the window).</p>
 *
 * <p>VirtualBox's {@code isDisableDrawOverlays} setting is not ported (BlackBox has no such
 * setting); the permission-denied short-circuit is therefore omitted.</p>
 */
public class WindowSessionStub extends BinderInvocationStub {
    public static final String TAG = "WindowSessionStub";

    private final IInterface mSession;

    public WindowSessionStub(IInterface session) {
        super(session.asBinder());
        mSession = session;
    }

    @Override
    protected Object getWho() {
        return mSession;
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        // The session is patched in place by WindowManagerGlobal; nothing to replace.
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    /**
     * Public accessor kept for {@code WindowManagerStub.OpenSession}, which needs the proxied
     * session interface.
     */
    @Override
    public Object getProxyInvocation() {
        return super.getProxyInvocation();
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new WindowParamsMethodHook("add"));
        addMethodHook(new WindowParamsMethodHook("addToDisplay"));
        addMethodHook(new WindowParamsMethodHook("addToDisplayWithoutInputChannel"));
        addMethodHook(new WindowParamsMethodHook("addWithoutInputChannel"));
        addMethodHook(new WindowParamsMethodHook("relayout"));
        addMethodHook(new WindowParamsMethodHook("addToDisplayAsUser"));
    }

    /**
     * Shared hook implementing VirtualBox's {@code BaseMethodProxy}.
     */
    static class WindowParamsMethodHook extends StaticMethodHook {

        WindowParamsMethodHook(String name) {
            super(name);
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (args != null) {
                for (Object arg : args) {
                    if (arg instanceof WindowManager.LayoutParams) {
                        rewriteParams((WindowManager.LayoutParams) arg);
                    }
                }
            }
            return super.hook(who, method, args);
        }

        private static void rewriteParams(WindowManager.LayoutParams attrs) {
            attrs.packageName = ProcessCore.getInstance().getHostPackageName();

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
                android.app.Application application = BClient.getApplication();
                if (application != null && application.getApplicationInfo() != null) {
                    return application.getApplicationInfo().targetSdkVersion;
                }
            } catch (Throwable ignored) {
                // fall through
            }
            return Build.VERSION_CODES.O;
        }
    }
}
