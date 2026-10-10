package xin.micro.blackbox.client.hook.proxies.view;

import android.os.IBinder;

import java.lang.reflect.Method;

import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.StaticMethodHook;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * Ported from the upstream snapshot's {@code service/ISensitiveContentProtectionManagerProxy}.
 *
 * <p>Android 14+ added {@code sensitive_content_protection_service}. The only entry point,
 * {@code setSensitiveContentProtection}, carries the requesting package; a virtual app would send
 * its own package name and be rejected. The hook rewrites any installed virtual package argument to
 * the host package.</p>
 */
public class SensitiveContentProtectionStub extends BinderInvocationStub {

    private static final String SERVICE_NAME = "sensitive_content_protection_service";
    private static final String STUB_CLASS = "android.view.ISensitiveContentProtectionManager$Stub";

    public SensitiveContentProtectionStub() {
        super(ServiceManager.getService.call(SERVICE_NAME));
    }

    @Override
    protected Object getWho() {
        IBinder binder = ServiceManager.getService.call(SERVICE_NAME);
        if (binder == null) {
            return null;
        }
        try {
            Class<?> stubClass = Class.forName(STUB_CLASS);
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
        addMethodHook(new StaticMethodHook("setSensitiveContentProtection") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                MethodParameterUtils.replaceAllAppPkg(args);
                return super.hook(who, method, args);
            }
        });
    }
}
