package xin.micro.blackbox.client.hook.proxies.net;

import android.content.Context;
import android.os.Binder;

import java.lang.reflect.Method;

import mirror.android.net.IConnectivityManager;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.MethodHook;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * Created by Milk on 4/12/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class ConnectivityManagerStub extends BinderInvocationStub {
    public ConnectivityManagerStub() {
        super(ServiceManager.getService.call(Context.CONNECTIVITY_SERVICE));
    }

    @Override
    protected Object getWho() {
        return IConnectivityManager.Stub.asInterface.call(ServiceManager.getService.call(Context.CONNECTIVITY_SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.CONNECTIVITY_SERVICE);
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new ListenForNetwork());
        addMethodHook(new RegisterNetworkCallback());
        addMethodHook(new SendRequestForNetwork());
    }

    /**
     * 拦截 listenForNetwork 方法 - 这是系统服务的核心方法
     * 需要模拟宿主进程的UID来调用，避免权限检查失败
     */
    private static class ListenForNetwork extends MethodHook {
        @Override
        protected String getMethodName() {
            return "listenForNetwork";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            long token = Binder.clearCallingIdentity();
            MethodParameterUtils.replaceLastAppPkg(args);
            try {
                // 使用宿主的身份调用系统服务
                return method.invoke(who, args);
            } finally {
                Binder.restoreCallingIdentity(token);
            }
        }
    }

    /**
     * 拦截 registerNetworkCallback 方法
     */
    private static class RegisterNetworkCallback extends MethodHook {
        @Override
        protected String getMethodName() {
            return "registerNetworkCallback";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            long token = Binder.clearCallingIdentity();
            try {
                return method.invoke(who, args);
            } finally {
                Binder.restoreCallingIdentity(token);
            }
        }
    }

    /**
     * 拦截 sendRequestForNetwork 方法
     */
    private static class SendRequestForNetwork extends MethodHook {
        @Override
        protected String getMethodName() {
            return "sendRequestForNetwork";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            long token = Binder.clearCallingIdentity();
            try {
                return method.invoke(who, args);
            } finally {
                Binder.restoreCallingIdentity(token);
            }
        }
    }
}
