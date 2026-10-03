package xin.micro.blackbox.client.hook.proxies.net;

import android.content.Context;
import android.os.Binder;
import android.os.IInterface;

import java.lang.reflect.Method;

import mirror.android.net.IConnectivityManager;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.MethodHook;
import xin.micro.blackbox.client.hook.base.ResultStaticMethodHook;
import xin.micro.blackbox.share.process.ProcessCore;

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
        // framework / 宿主自身可能在注入之前就 getSystemService(CONNECTIVITY_SERVICE) 了，
        // 那时 ConnectivityManager 已经把真实 binder 缓存在自己的 mService 字段里，
        // 之后不会再查 ServiceManager.sCache。这里把实例上缓存的那份也换掉，
        // 与 WifiManagerStub / AlarmManagerStub 的做法保持一致。
        try {
            android.net.ConnectivityManager connectivityManager = (android.net.ConnectivityManager)
                    ProcessCore.getInstance().getContext().getSystemService(Context.CONNECTIVITY_SERVICE);
            if (connectivityManager != null
                    && mirror.android.net.ConnectivityManager.mService != null) {
                mirror.android.net.ConnectivityManager.mService.set(
                        connectivityManager, (IInterface) proxyInvocation);
            }
        } catch (Throwable e) {
            e.printStackTrace();
        }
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
     * 对所有 IConnectivityManager 方法做统一的“调用包名还原”。
     *
     * <p>Android 用 (Binder.getCallingUid(), callingPackage) 两个参数共同标识调用方。
     * 在黑盒里 uid 是宿主的，而 guest 传进来的包名是它自己的（如 com.tencent.mobileqq），
     * ConnectivityService 会直接抛
     * {@code SecurityException: Package xxx does not belong to uid yyy}。</p>
     *
     * <p>旧实现只在 listenForNetwork / getNetworkCapabilities / requestNetwork 三个方法里
     * 还原包名，而 registerNetworkCallback、registerDefaultNetworkCallback、
     * sendRequestForNetwork 完全没还原——这三者恰恰是应用（QQ）用来感知“当前有没有网”的
     * 入口。任何一个抛 SecurityException，应用就会一直认为无网络。</p>
     */
    @Override
    public Object invoke(Object proxy, Method method, Object[] args) throws Throwable {
        replaceGuestCallingPackage(args);
        return super.invoke(proxy, method, args);
    }

    /**
     * 把参数中“恰好等于当前 guest 包名”的项换成宿主包名。
     *
     * <p>刻意比 {@code MethodParameterUtils#replaceLastAppPkg} 更严格：后者无条件替换最后一个
     * String 参数，而在较新的 AIDL 签名里最后一个 String 往往是 callingAttributionTag
     * 而不是 callingPackage，会被改坏。</p>
     */
    private static void replaceGuestCallingPackage(Object[] args) {
        if (args == null || args.length == 0) {
            return;
        }
        String guestPackage = BClient.getVPackageName();
        if (guestPackage == null) {
            return;
        }
        String hostPackage = ProcessCore.getInstance().getHostPackageName();
        for (int i = 0; i < args.length; i++) {
            if (guestPackage.equals(args[i])) {
                args[i] = hostPackage;
            }
        }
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
     * BlackBox 环境下调用方 uid 是宿主的，包名是 guest 的，
     * 二者不匹配会抛 SecurityException: Package xxx does not belong to yyy。
     *
     * 包名替换已由 {@link #replaceGuestCallingPackage(Object[])} 在 invoke 里统一完成。
     */
    private static class GetNetworkCapabilities extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getNetworkCapabilities";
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
            try {
                return method.invoke(who, args);
            } finally {
                Binder.restoreCallingIdentity(token);
            }
        }
    }
}
