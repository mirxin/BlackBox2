package xin.micro.blackbox.client.hook.proxies.telephony;

import android.os.IBinder;

import java.lang.reflect.Method;

import mirror.android.os.ServiceManager;
import mirror.com.android.internal.telephony.ITelephonyRegistry;   // 注意这里
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.MethodHook;
import xin.micro.blackbox.client.hook.base.ReplaceSequencePkgMethodHook;
import xin.micro.blackbox.share.process.ProcessCore;

public class TelephonyRegistryStub extends BinderInvocationStub {

    private static final String SERVICE_NAME = "telephony.registry";

    public TelephonyRegistryStub() {
        super(ServiceManager.getService.call(SERVICE_NAME));
    }

    @Override
    protected Object getWho() {
        IBinder binder = ServiceManager.getService.call(SERVICE_NAME);
        return ITelephonyRegistry.Stub.asInterface.call(binder);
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
        addMethodHook(new Listen());
        addMethodHook(new ListenWithEventList());
        addMethodHook(new AddOnSubscriptionsChangedListener());
        // Ported from VirtualBox TelephonyRegistryStub (the fake-location event filtering needs
        // a virtual-location subsystem BlackBox does not have; the package rewrite is kept).
        addMethodHook(new ReplaceSequencePkgMethodHook("listenForSubscriber", 1));
    }

    /** 把 args 里所有匹配虚拟包名的 String 替换成宿主包名，绕过 system_server 的 UID 校验 */
    static void replacePackageInArgs(Object[] args) {
        if (args == null) {
            return;
        }
        for (int i = 0; i < args.length; i++) {
            if (args[i] instanceof String) {
                String s = (String) args[i];
                if (isVirtualPackage(s)) {
                    args[i] = ProcessCore.getInstance().getHostPackageName();
                }
            }
        }
    }

    static boolean isVirtualPackage(String s) {
        if (s == null) {
            return false;
        }
        // 用你框架里已有的虚拟包名判断逻辑替换这里
        return BClient.getVPackageName() != null && s.equals(BClient.getVPackageName());
    }

    static class Listen extends MethodHook {
        @Override
        protected String getMethodName() {
            return "listen";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            replacePackageInArgs(args);
            return method.invoke(who, args);
        }
    }

    static class ListenWithEventList extends MethodHook {
        @Override
        protected String getMethodName() {
            return "listenWithEventList";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            replacePackageInArgs(args);
            return method.invoke(who, args);
        }
    }

    static class AddOnSubscriptionsChangedListener extends MethodHook {
        @Override
        protected String getMethodName() {
            return "addOnSubscriptionsChangedListener";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            replacePackageInArgs(args);
            return method.invoke(who, args);
        }
    }
}