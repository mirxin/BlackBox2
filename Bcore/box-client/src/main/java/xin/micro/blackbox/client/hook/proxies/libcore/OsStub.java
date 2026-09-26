package xin.micro.blackbox.client.hook.proxies.libcore;

import android.system.ErrnoException;
import android.util.Log;

import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;

import mirror.libcore.io.Libcore;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.ClassInvocationStub;
import xin.micro.blackbox.client.hook.MethodHook;

/**
 * Created by Milk on 4/9/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class OsStub extends ClassInvocationStub {
    public static final String TAG = "OsStub";
    private Object mBase;

    public OsStub() {
        mBase = Libcore.os.get();
    }

    @Override
    protected Object getWho() {
        return mBase;
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        Libcore.os.set(proxyInvocation);
    }

    @Override
    protected void onBindMethod() {
        addMethodHook(new Getuid());
        addMethodHook(new Connect());
    }

    @Override
    public boolean isBadEnv() {
        return Libcore.os.get() != getProxyInvocation();
    }

    @Override
    public Object invoke(Object proxy, Method method, Object[] args) throws Throwable {
        // Log.e("A","aA "+method.getName());
        if (args != null) {
            for (int i = 0; i < args.length; i++) {
                if (args[i] == null)
                    continue;
                if (args[i] instanceof String && ((String) args[i]).startsWith("/")) {
                    String orig = (String) args[i];
                    // args[i] = IOManager.get().redirectPath(orig);// TODO WARNING
                //    if (!ObjectsCompat.equals(orig, args[i])) { //import xin.micro.blackbox.utils.compat.ObjectsCompat;
                //        Log.d(TAG, "redirectPath: " + orig + "  => " + args[i]);
                //    }
                }
            }
        }
        return super.invoke(proxy, method, args);
    }

    static class Getuid extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getuid";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            int uid = (int) method.invoke(who, args);
//            if (!BClient.getClient().isInit()) {
//                return uid;
//            }
            return uid;
        }
    }

    static class Access extends MethodHook {
        @Override
        protected String getMethodName() {
            return "access";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            String path = (String) args[0];
            Log.d(TAG, "access: " + path);
            try {
                return method.invoke(who, args);
            } catch (Throwable e) {
                if (e instanceof InvocationTargetException) {
                    Throwable cause = e.getCause();
                    if (cause instanceof ErrnoException) {
                        throw new SecurityException("Access denied: " + cause.getMessage());
                    } else {
                        throw cause;
                    }
                } else {
                    throw e;
                }
            }
        }
    }

static class Connect extends MethodHook {
    @Override
    protected String getMethodName() {
        return "connect";
    }

    @Override
    protected Object hook(Object who, Method method, Object[] args) throws Throwable {
        try {
            return method.invoke(who, args);
        } catch (Throwable e) {
            if (e instanceof InvocationTargetException) {
                Throwable cause = e.getCause();
                if (cause instanceof ErrnoException) {
                    int errno = ((ErrnoException) cause).errno;
                    // EINPROGRESS (115)：非阻塞 connect 正常返回，必须原样抛出，
                    // 交由上层 IoBridge.connect 的 poll 逻辑处理
                    if (errno == 115 /* OsConstants.EINPROGRESS */) {
                        throw cause;
                    }
                }
                throw cause;
            }
            throw e;
        }
    }
}
}
