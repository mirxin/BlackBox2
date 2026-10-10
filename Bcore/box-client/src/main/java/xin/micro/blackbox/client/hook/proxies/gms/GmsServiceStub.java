package xin.micro.blackbox.client.hook.proxies.gms;

import android.os.IBinder;

import java.lang.reflect.Field;
import java.lang.reflect.Method;

import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.StaticMethodHook;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.share.process.ProcessCore;

/**
 * Ported from the upstream snapshot's {@code service/GmsProxy}.
 *
 * <p>Google Play services exposes its broker as the binder service {@code "gms"}. BlackBox had no
 * GMS handling at all, so Google-dependent apps saw the host's package/uid inside
 * {@code GetServiceRequest} and failed to obtain a service. This stub rewrites the request's
 * {@code packageName} (and any installed virtual package argument) to the host package.</p>
 *
 * <p>The GMS classes live in Google Play services' own class loader; when they are not resolvable
 * the interface lookup returns {@code null} and the stub is skipped, so this is safe on devices
 * without Play services.</p>
 */
public class GmsServiceStub extends BinderInvocationStub {

    private static final String SERVICE_NAME = "gms";

    private static final String[] BROKER_STUB_CLASSES = new String[]{
            "com.google.android.gms.common.internal.IGmsServiceBroker$Stub",
            "com.google.android.gms.common.api.internal.IGmsServiceBroker$Stub",
            "com.google.android.gms.common.IGmsServiceBroker$Stub",
    };

    public GmsServiceStub() {
        super(ServiceManager.getService.call(SERVICE_NAME));
    }

    @Override
    protected Object getWho() {
        IBinder binder = ServiceManager.getService.call(SERVICE_NAME);
        if (binder == null) {
            return null;
        }
        for (String className : BROKER_STUB_CLASSES) {
            try {
                Class<?> stubClass = Class.forName(className);
                Method asInterface = stubClass.getMethod("asInterface", IBinder.class);
                Object iface = asInterface.invoke(null, binder);
                if (iface != null) {
                    return iface;
                }
            } catch (Throwable ignored) {
            }
        }
        return null;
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
        addMethodHook(new StaticMethodHook("getService") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                MethodParameterUtils.replaceAllAppPkg(args);
                if (args != null) {
                    for (Object arg : args) {
                        if (arg != null && arg.getClass().getName().contains("GetServiceRequest")) {
                            setPackageName(arg);
                        }
                    }
                }
                return super.hook(who, method, args);
            }
        });
    }

    /** Best-effort rewrite of {@code GetServiceRequest.packageName}. */
    private static void setPackageName(Object request) {
        try {
            Field field = request.getClass().getDeclaredField("packageName");
            field.setAccessible(true);
            field.set(request, ProcessCore.getInstance().getHostPackageName());
        } catch (Throwable ignored) {
            // Field name differs across GMS versions - the string rewrite above still applies.
        }
    }
}
