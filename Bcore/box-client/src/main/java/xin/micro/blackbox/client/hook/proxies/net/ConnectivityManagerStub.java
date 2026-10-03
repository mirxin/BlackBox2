package xin.micro.blackbox.client.hook.proxies.net;

import android.content.Context;
import android.os.Binder;

import java.lang.reflect.Method;

import mirror.android.net.IConnectivityManager;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.MethodHook;
import xin.micro.blackbox.client.hook.base.ResultStaticMethodHook;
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
        addMethodHook(new GetNetworkCapabilities());
        // Ported from VirtualBox connectivity/ConnectivityStub.
        addMethodHook(new ResultStaticMethodHook("isTetheringSupported", true));
        addMethodHook(new RequestNetwork());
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

    /**
     * 拦截 getNetworkCapabilities 方法
     *
     * Android 高版本 ConnectivityService.getNetworkCapabilities 内部会调用
     * AppOpsManager.checkPackage(packageName, uid)，校验调用方 UID 与传入包名是否匹配。
     * BlackBox 环境下调用方是虚拟 UID（如 10205），包名是宿主的包名，
     * 二者不匹配会抛 SecurityException: Package xxx does not belong to yyy。
     *
     * 处理方式：清掉调用身份，并把参数里的包名替换为宿主真实包名。
     */
    private static class GetNetworkCapabilities extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getNetworkCapabilities";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            long token = Binder.clearCallingIdentity();
            MethodParameterUtils.replaceLastAppPkg(args);
            try {
                return method.invoke(who, args);
            } finally {
                Binder.restoreCallingIdentity(token);
            }
        }
    }

    /**
     * Ported from VirtualBox connectivity/ConnectivityStub's R+ {@code requestNetwork} hook,
     * following the same identity/pkg handling as the other callbacks in this stub.
     */
    private static class RequestNetwork extends MethodHook {
        @Override
        protected String getMethodName() {
            return "requestNetwork";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            long token = Binder.clearCallingIdentity();
            MethodParameterUtils.replaceLastAppPkg(args);
            try {
                return method.invoke(who, args);
            } finally {
                Binder.restoreCallingIdentity(token);
            }
        }
    }
}
