package xin.micro.blackbox.client.hook.delegate;

import xin.micro.blackbox.client.utils.MethodParameterUtils;

import android.app.IServiceConnection;
import android.content.ComponentName;
import android.content.Intent;
import android.os.IBinder;
import android.os.IInterface;
import android.os.RemoteException;

import java.lang.reflect.InvocationHandler;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import java.util.Map;
import java.util.WeakHashMap;

import android.util.Log;

//WARN 这是个错误实现
//createProxy返回了 IServiceConnection 实际需要IServiceConnection.Stub
/**
 * 基于 java.lang.reflect.Proxy 的 IServiceConnection 代理。
 *
 * 相比继承 IServiceConnection.Stub 的旧方案：
 * 1. 不依赖任何版本的方法签名，connected 参数用 args[] 自适应；
 * 2. asBinder() 返回 mProxyBinder，可观测系统对 IBinder 的调用，同时透传原 binder 的语义；
 * 3. queryLocalInterface() 返回 proxy 本身，避免系统走 Stub 的本地分支。
 */
public final class ServiceConnectionStubX implements InvocationHandler {

    private static final String TAG = "ServiceConnectionStubX";

    /** key = 原始 IServiceConnection.asBinder()，value = 代理对象 */
    private static final Map<IBinder, IServiceConnection> PROXY_CACHE = new WeakHashMap<>();

    private final IServiceConnection mBase;
    private final IBinder mBaseBinder;

    /** 对外暴露的代理 Binder：asBinder() 返回它，用于观测系统调用 */
    private final IBinder mProxyBinder;

    /** 目标 ComponentName，可能为 null（表示不替换） */
    private volatile ComponentName mTargetComponent;

    private ServiceConnectionStubX(IServiceConnection base, ComponentName target) {
        this.mBase = base;
        this.mBaseBinder = base.asBinder();
        this.mTargetComponent = target;

        // 关键：为原始 binder 创建可观测代理
        this.mProxyBinder = (IBinder) Proxy.newProxyInstance(
            mBaseBinder.getClass().getClassLoader(),
            MethodParameterUtils.getAllInterface(mBaseBinder.getClass()), new BinderInvocationHandler(mBaseBinder));
    }

    // ====================== 对外入口 ======================

    public static IServiceConnection createProxy(IServiceConnection base, Intent intent) {
        if (base == null) return null;
        ComponentName target = (intent != null) ? intent.getComponent() : null;
        return createProxy(base, target);
    }

    public static IServiceConnection createProxy(IServiceConnection base, ComponentName target) {
        if (base == null) return null;

        if (Proxy.isProxyClass(base.getClass())
                && Proxy.getInvocationHandler(base) instanceof ServiceConnectionStubX) {
            ((ServiceConnectionStubX) Proxy.getInvocationHandler(base)).mTargetComponent = target;
            return base;
        }

        IBinder key = base.asBinder();
        synchronized (PROXY_CACHE) {
            IServiceConnection cached = PROXY_CACHE.get(key);
            if (cached != null) {
                ServiceConnectionStubX h = (ServiceConnectionStubX) Proxy.getInvocationHandler(cached);
                h.mTargetComponent = target;
                return cached;
            }
        }

        ServiceConnectionStubX handler = new ServiceConnectionStubX(base, target);
        IServiceConnection proxy = (IServiceConnection) Proxy.newProxyInstance(
                IServiceConnection.class.getClassLoader(),
                new Class<?>[]{IServiceConnection.class},
                handler);

        try {
            key.linkToDeath(() -> {
                synchronized (PROXY_CACHE) {
                    PROXY_CACHE.remove(key);
                }
            }, 0);
        } catch (RemoteException ignored) {
        }

        synchronized (PROXY_CACHE) {
            PROXY_CACHE.put(key, proxy);
        }
        return proxy;
    }

    /** 兼容旧调用：从原始 binder 反查代理 */
    public static IServiceConnection getDelegate(IBinder iBinder) {
        synchronized (PROXY_CACHE) {
            return PROXY_CACHE.get(iBinder);
        }
    }

    public static ServiceConnectionStubX getHandler(IServiceConnection proxy) {
        if (proxy == null || !Proxy.isProxyClass(proxy.getClass())) return null;
        InvocationHandler h = Proxy.getInvocationHandler(proxy);
        return (h instanceof ServiceConnectionStubX) ? (ServiceConnectionStubX) h : null;
    }

    // ====================== IServiceConnection 代理 ======================

    @Override
    public Object invoke(Object proxy, Method method, Object[] args) throws Throwable {
        final String name = method.getName();
        Log.i(TAG, "Metchod called -> name=" + name);

        switch (name) {
            case "asBinder":
                // Log.i("TTTTZZZZZ","AAAA "+mProxyBinder);
                return mBaseBinder;                // ★ 返回可观测的代理 binder
            case "queryLocalInterface":
                return proxy;
            case "equals":
                return args != null && args.length == 1 && proxy == args[0];
            case "hashCode":
                return System.identityHashCode(proxy);
            case "toString":
                return "ServiceConnectionStubX{" + mBaseBinder + "}";
            case "connected":
                return handleConnected(method, args);
            default:
                return invokeBase(method, args);
        }
    }

    private Object handleConnected(Method method, Object[] args) throws Throwable {
        if (args == null) {
            return invokeBase(method, null);
        }
        Object[] newArgs = args.clone();
        ComponentName target = mTargetComponent;
        if (target != null) {
            for (int i = 0; i < newArgs.length; i++) {
                if (newArgs[i] instanceof ComponentName) {
                    newArgs[i] = target;
                    break;
                }
            }
        }
        return invokeBase(method, newArgs);
    }

    private Object invokeBase(Method method, Object[] args) throws Throwable {
        try {
            return method.invoke(mBase, args);
        } catch (InvocationTargetException e) {
            Throwable cause = e.getCause();
            throw (cause != null) ? cause : e;
        }
    }

    // ====================== IBinder 代理 ======================

    /**
     * 代理 IBinder，拦截所有方法调用并打印，然后转发给原始 binder。
     * 这是观测 asBinder() 返回后被调用什么方法的入口。
     */
    private static final class BinderInvocationHandler implements InvocationHandler {
        private final IBinder mDelegate;

        BinderInvocationHandler(IBinder delegate) {
            this.mDelegate = delegate;
        }

        @Override
        public Object invoke(Object proxy, Method method, Object[] args) throws Throwable {
            final String name = method.getName();

            // 打印调用栈，看看是谁在调
            Log.i(TAG, "IBinder." + name + " args=" + formatArgs(args));

            switch (name) {
                // ---- 保持语义正确的方法 ----
                case "queryLocalInterface":
                    // 系统常借此拿本地接口，返回 null 让其走 transact 或用我们自己的连接
                    // 如果你希望系统拿到原对象的本地接口，就 return mDelegate.queryLocalInterface((String) args[0]);
                    return null;

                case "getInterfaceDescriptor":
                    // 返回原描述符，避免系统因描述符不对拒绝
                    try {
                        return mDelegate.getInterfaceDescriptor();
                    } catch (RemoteException e) {
                        return null;
                    }

                case "equals":
                    return args != null && args.length == 1 && args[0] == mDelegate;

                case "hashCode":
                    return mDelegate.hashCode();   // 用原 binder 的哈希，保持 key 语义

                // case "toString":
                //     return "ProxyBinder(" + mDelegate + ")";
            }

            // 其余全部转发：transact / pingBinder / isBinderAlive / linkToDeath / unlinkToDeath ...
            try {
                return method.invoke(mDelegate, args);
            } catch (InvocationTargetException e) {
                Throwable cause = e.getCause();
                Log.w(TAG, "IBinder." + name + " threw " + cause);
                throw (cause != null) ? cause : e;
            }
        }

        private String formatArgs(Object[] args) {
            if (args == null || args.length == 0) return "[]";
            StringBuilder sb = new StringBuilder("[");
            for (int i = 0; i < args.length; i++) {
                if (i > 0) sb.append(", ");
                Object a = args[i];
                if (a instanceof IBinder) {
                    sb.append("IBinder@").append(Integer.toHexString(System.identityHashCode(a)));
                } else {
                    sb.append(a);
                }
            }
            return sb.append("]").toString();
        }
    }
}