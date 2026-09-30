package xin.micro.blackbox.client.hook.proxies.view;

import android.content.ComponentName;

import java.lang.reflect.Field;
import java.lang.reflect.Method;

import mirror.android.os.ServiceManager;
import mirror.android.view.IAutoFillManager;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.client.StubManifest;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.MethodHook;
import xin.micro.blackbox.client.hook.base.ReplaceLastPkgMethodHook;
import xin.micro.blackbox.client.hook.base.ReplaceLastUserIdMethodHook;

/**
 * Autofill service ({@code autofill}).
 *
 * <p>Original BlackBox stub only handled {@code startSession}. Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.view.AutoFillManagerStub}: the remaining session lifecycle
 * entry points now get the user id / package rewritten. The ComponentName is still redirected to
 * BlackBox's stub activity (VirtualBox instead reuses the original class name), because that is
 * BlackBox's deliberate host-side redirection.</p>
 */
public class AutofillManagerStub extends BinderInvocationStub {
    public static final String TAG = "AutofillManagerStub";

    private static final String AUTO_FILL_NAME = "autofill";

    public AutofillManagerStub() {
        super(ServiceManager.getService.call(AUTO_FILL_NAME));
    }

    @Override
    protected Object getWho() {
        return IAutoFillManager.Stub.asInterface.call(ServiceManager.getService.call(AUTO_FILL_NAME));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(AUTO_FILL_NAME);
        // The client-side AutofillManager caches its own service instance.
        try {
            Object instance = ProcessCore.getInstance().getContext().getSystemService(AUTO_FILL_NAME);
            if (instance != null) {
                Field serviceField = instance.getClass().getDeclaredField("mService");
                serviceField.setAccessible(true);
                serviceField.set(instance, proxyInvocation);
            }
        } catch (Throwable ignored) {
            // Reflection is best-effort; the ServiceManager cache replacement already applies.
        }
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new ReplaceComponentMethodHook("startSession"));
        addMethodHook(new ReplaceComponentMethodHook("updateOrRestartSession"));
        addMethodHook(new ReplaceLastPkgMethodHook("isServiceEnabled"));
        addMethodHook(new ReplaceLastUserIdMethodHook("addClient"));
        addMethodHook(new ReplaceLastUserIdMethodHook("removeClient"));
        addMethodHook(new ReplaceLastUserIdMethodHook("updateSession"));
        addMethodHook(new ReplaceLastUserIdMethodHook("finishSession"));
        addMethodHook(new ReplaceLastUserIdMethodHook("cancelSession"));
        addMethodHook(new ReplaceLastUserIdMethodHook("setAuthenticationResult"));
        addMethodHook(new ReplaceLastUserIdMethodHook("setHasCallback"));
        addMethodHook(new ReplaceLastUserIdMethodHook("disableOwnedAutofillServices"));
        addMethodHook(new ReplaceLastUserIdMethodHook("isServiceSupported"));
    }

    /**
     * Rewrites every {@link ComponentName} argument to the host stub activity, then delegates to
     * {@link ReplaceLastPkgMethodHook}.
     */
    static class ReplaceComponentMethodHook extends ReplaceLastPkgMethodHook {

        ReplaceComponentMethodHook(String name) {
            super(name);
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (args != null) {
                for (int i = 0; i < args.length; i++) {
                    if (args[i] instanceof ComponentName) {
                        args[i] = new ComponentName(ProcessCore.getInstance().getHostPackageName(),
                                StubManifest.getStubActivity(BClient.getVPid()));
                    }
                }
            }
            return super.hook(who, method, args);
        }
    }
}
