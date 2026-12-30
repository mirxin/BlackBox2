/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
package xin.micro.blackbox.client.hook.binder;

import android.os.IBinder;
import android.util.Log;

import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

import mirror.android.os.ServiceManager;

/** ask-real 唯一入口：从 ServiceManager 取真实 binder，反射 $Stub.asInterface 后调用；同接口嵌套直通由 native 闸门保证。 */
public final class NativeCalls {
    private static final String TAG = "NativeCalls";

    // <proxyClass>#<method>@<argc> -> Method
    private static final Map<String, Method> METHODS = new ConcurrentHashMap<>();
    // descriptor -> $Stub.asInterface
    private static final Map<String, Method> AS_INTERFACE = new ConcurrentHashMap<>();
    // descriptor -> interface Class（失败用 MISSING 占位）
    private static final Map<String, Class<?>> INTERFACES = new ConcurrentHashMap<>();
    // serviceName -> 上次见到的 binder 与对应 proxy
    private static final Map<String, Real> REALS = new ConcurrentHashMap<>();
    // ConcurrentHashMap 不收 null。
    private static final Class<?> MISSING = NativeCalls.class;
    private static final Object[] EMPTY = new Object[0];

    private NativeCalls() {
    }

    /** 按服务名代问真实服务；args 按声明顺序（out 参数给可写空对象）；真实服务异常解包上抛。 */
    public static Object call(String serviceName, String methodName, Object... args) throws Throwable {
        Real real = real(serviceName);
        if (real == null) {
            throw new IllegalStateException("no real binder for service " + serviceName);
        }
        return invoke(real, methodName, args);
    }

    /** 同 call，受检 Throwable 包成 RuntimeException（beforeHook 不能声明 throws）。 */
    public static Object callUnchecked(String serviceName, String methodName, Object... args) {
        try {
            return call(serviceName, methodName, args);
        } catch (RuntimeException e) {
            throw e;
        } catch (Error e) {
            throw e;
        } catch (Throwable t) {
            throw new RuntimeException(t);
        }
    }

    /** 失败吞成 null（SecurityException 不能冒到访客进程）。 */
    public static Object callQuietly(String serviceName, String methodName, Object... args) {
        try {
            return call(serviceName, methodName, args);
        } catch (Throwable t) {
            Log.w(TAG, "real call " + serviceName + "/" + methodName + " failed", t);
            return null;
        }
    }

    /** 已持有 binder（无命名服务，如 IWindowSession）时直接代问。 */
    public static Object callOn(IBinder binder, String methodName, Object... args) throws Throwable {
        if (binder == null) {
            throw new IllegalStateException("null binder for " + methodName);
        }
        Real real = proxyOf(binder);
        return invoke(real, methodName, args);
    }

    /** 取真实 binder，未命中返回 null。 */
    public static IBinder binderOf(String serviceName) {
        Real real = real(serviceName);
        return real == null ? null : real.binder;
    }

    /** 描述符 -> 接口 Class（@hide 可用，framework 在 boot classpath）；拿不到返回 null。 */
    public static Class<?> interfaceOf(String descriptor) {
        if (descriptor == null) {
            return null;
        }
        Class<?> type = INTERFACES.get(descriptor);
        if (type == null) {
            type = MISSING;
            try {
                type = Class.forName(descriptor);
            } catch (Throwable t) {
                Log.w(TAG, "cannot resolve interface " + descriptor, t);
            }
            INTERFACES.putIfAbsent(descriptor, type);
        }
        return type == MISSING ? null : type;
    }

    private static Real real(String serviceName) {
        if (serviceName == null) {
            return null;
        }
        IBinder binder;
        try {
            binder = ServiceManager.getService.call(serviceName);
        } catch (Throwable t) {
            Log.w(TAG, "ServiceManager.getService(" + serviceName + ") failed", t);
            return null;
        }
        if (binder == null) {
            return null;
        }
        Real cached = REALS.get(serviceName);
        if (cached != null && cached.binder == binder) {
            return cached;
        }
        // 服务被换掉或首次见：重建 proxy。
        Real created = proxyOf(binder);
        REALS.put(serviceName, created);
        return created;
    }

    private static Real proxyOf(IBinder binder) {
        String descriptor;
        try {
            descriptor = binder.getInterfaceDescriptor();
        } catch (Throwable t) {
            throw new IllegalStateException("cannot read interface descriptor", t);
        }
        if (descriptor == null) {
            throw new IllegalStateException("binder has no interface descriptor");
        }
        return new Real(binder, asInterface(descriptor, binder));
    }

    private static Object asInterface(String descriptor, IBinder binder) {
        Method asInterface = AS_INTERFACE.get(descriptor);
        if (asInterface == null) {
            try {
                Class<?> stub = Class.forName(descriptor + "$Stub");
                try {
                    asInterface = stub.getMethod("asInterface", IBinder.class);
                } catch (NoSuchMethodException e) {
                    asInterface = stub.getDeclaredMethod("asInterface", IBinder.class);
                    asInterface.setAccessible(true);
                }
            } catch (Throwable t) {
                throw new IllegalStateException("cannot resolve " + descriptor + "$Stub", t);
            }
            AS_INTERFACE.putIfAbsent(descriptor, asInterface);
        }
        try {
            return asInterface.invoke(null, binder);
        } catch (Throwable t) {
            throw new IllegalStateException("asInterface(" + descriptor + ") failed", t);
        }
    }

    private static Object invoke(Real real, String methodName, Object[] args) throws Throwable {
        if (methodName == null) {
            throw new IllegalArgumentException("methodName must not be null");
        }
        final Object[] actual = args == null ? EMPTY : args;
        final String key = real.proxy.getClass().getName() + '#' + methodName + '@' + actual.length;
        Method method = METHODS.get(key);
        if (method == null) {
            method = findMethod(real.proxy.getClass(), methodName, actual);
            if (method == null) {
                throw new NoSuchMethodException(methodName + "/" + actual.length
                        + " on " + real.proxy.getClass().getName());
            }
            method.setAccessible(true);
            METHODS.putIfAbsent(key, method);
        }
        try {
            return method.invoke(real.proxy, actual);
        } catch (InvocationTargetException e) {
            // 解包真实服务异常原样上抛。
            Throwable cause = e.getCause();
            throw cause != null ? cause : e;
        }
    }

    // AIDL 不允许同名重载；按名字 + 参数个数匹配（防 $Stub$Proxy 同名本地重载），类型不符回退同个数。
    private static Method findMethod(Class<?> type, String name, Object[] args) {
        Method fallback = null;
        for (Method candidate : type.getMethods()) {
            if (!candidate.getName().equals(name)) {
                continue;
            }
            if (candidate.getParameterCount() != args.length) {
                continue;
            }
            if (parametersMatch(candidate.getParameterTypes(), args)) {
                return candidate;
            }
            if (fallback == null) {
                fallback = candidate;
            }
        }
        return fallback;
    }

    private static boolean parametersMatch(Class<?>[] types, Object[] args) {
        for (int i = 0; i < types.length; i++) {
            Object arg = args[i];
            if (arg == null) {
                if (types[i].isPrimitive()) {
                    return false;
                }
                continue;
            }
            if (!box(types[i]).isInstance(arg)) {
                return false;
            }
        }
        return true;
    }

    private static Class<?> box(Class<?> type) {
        if (!type.isPrimitive()) {
            return type;
        }
        if (type == int.class) {
            return Integer.class;
        }
        if (type == long.class) {
            return Long.class;
        }
        if (type == boolean.class) {
            return Boolean.class;
        }
        if (type == float.class) {
            return Float.class;
        }
        if (type == double.class) {
            return Double.class;
        }
        if (type == byte.class) {
            return Byte.class;
        }
        if (type == short.class) {
            return Short.class;
        }
        if (type == char.class) {
            return Character.class;
        }
        return type;
    }

    // 一次真实往返：binder 身份 + proxy。
    private static final class Real {
        final IBinder binder;
        final Object proxy;

        Real(IBinder binder, Object proxy) {
            this.binder = binder;
            this.proxy = proxy;
        }
    }
}
