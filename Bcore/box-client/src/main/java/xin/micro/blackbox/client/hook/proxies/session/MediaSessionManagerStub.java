package xin.micro.blackbox.client.hook.proxies.session;

import android.content.Context;
import android.os.IInterface;

import java.lang.reflect.InvocationHandler;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;

import mirror.android.media.session.ISessionManager;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.StaticMethodHook;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.share.process.ProcessCore;

/**
 * Media session service ({@code media_session}).
 *
 * <p>Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.media.session.SessionManagerStub}: the original BlackBox stub
 * only rewrote the package passed to {@code createSession}. VirtualBox additionally wraps the
 * returned {@code ISession} / its {@code ISessionController} so {@code adjustVolume} and
 * {@code setVolumeTo} are attributed to the host package too.</p>
 */
public class MediaSessionManagerStub extends BinderInvocationStub {

    public MediaSessionManagerStub() {
        super(ServiceManager.getService.call(Context.MEDIA_SESSION_SERVICE));
    }

    @Override
    protected Object getWho() {
        return ISessionManager.Stub.asInterface.call(ServiceManager.getService.call(Context.MEDIA_SESSION_SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.MEDIA_SESSION_SERVICE);
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new StaticMethodHook("createSession") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                if (args != null && args.length > 0 && args[0] instanceof String) {
                    args[0] = ProcessCore.getInstance().getHostPackageName();
                }
                final IInterface session = (IInterface) method.invoke(who, args);
                if (session == null) {
                    return null;
                }
                return createProxy(session, new InvocationHandler() {
                    @Override
                    public Object invoke(Object proxy, Method m, Object[] a) throws Throwable {
                        if ("getController".equals(m.getName())) {
                            final IInterface controller = (IInterface) m.invoke(session, a);
                            if (controller == null) {
                                return null;
                            }
                            return createProxy(controller, new InvocationHandler() {
                                @Override
                                public Object invoke(Object controllerProxy, Method cm, Object[] ca) throws Throwable {
                                    if ("setVolumeTo".equals(cm.getName()) || "adjustVolume".equals(cm.getName())) {
                                        MethodParameterUtils.replaceFirstAppPkg(ca);
                                    }
                                    return cm.invoke(controller, ca);
                                }
                            });
                        }
                        return m.invoke(session, a);
                    }
                });
            }
        });
    }

    private static Object createProxy(final IInterface iInterface, final InvocationHandler handler) {
        return Proxy.newProxyInstance(iInterface.getClass().getClassLoader(),
                iInterface.getClass().getInterfaces(), handler);
    }
}
