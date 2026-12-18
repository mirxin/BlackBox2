package xin.micro.blackbox.client.hook.binder;

import android.os.IBinder;
import android.util.Log;

import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

import mirror.android.os.ServiceManager;

/**
 * native binder 拦截下「代问真实服务」的唯一入口（ask-real）。
 *
 * <h3>为什么需要它</h3>
 * native 拦截跑在 {@code IPCThreadState::transact} 上，本层<b>拿不到目标 binder</b>：未认领的事务
 * 由 native 原样转发，而转发用的是调用方的原始 {@code Parcel}，{@code dispatch} 里解码出来的
 * {@code Object[]} 只是副本，改它不影响转发（{@code NativeBinderRegistry} 顶部有完整推导）。
 *
 * <p>所以「换掉 callingPackage 再去问系统」这类 hook 只能自己再发一次 binder 调用。这之所以不会
 * 无限递归，靠的是 {@code binder_hook.c} 里的<b>同接口重入闸门</b>：同一描述符已在本线程处理中时，
 * 嵌套 {@code transact} 直通真实服务。本类每次调用都落在那个闸门里，因此可以放心在
 * {@code beforeHook} 里同步调用。</p>
 *
 * <h3>接口类怎么来的</h3>
 * 用目标 binder 自己的 {@link IBinder#getInterfaceDescriptor()} 反查 {@code Class.forName}，
 * 再反射 {@code $Stub.asInterface}。这样调用方<b>不需要</b>为每个 @hide 接口准备 mirror —
 * framework 类都在 boot classpath 上，{@code Class.forName} 对 @hide 接口同样有效。
 *
 * <h3>线程与缓存</h3>
 * 跑在 binder 线程上，读过的人一律 {@code ConcurrentHashMap} 无锁命中（每个 ask-real 都要过
 * 这里的 1~2 次查表，不能放全局锁）。{@code ServiceManager.getService} 本身在 framework 里
 * 有缓存，但服务可能被换掉，所以每次调用都比对一次 binder 身份（与 {@code PackageManagerStub}
 * 的 {@code realBinder} 判据保持一致）：换了就重建 {@code proxy}，命中同一 binder 则直接复用。
 */
public final class NativeCalls {
    private static final String TAG = "NativeCalls";

    /**
     * 每个 `<proxyClass>#<method>@<argc>` 的反射方法，避免每次调用重新 getMethod。
     */
    private static final Map<String, Method> METHODS = new ConcurrentHashMap<>();
    /**
     * `<descriptor>` → 解析好的 $Stub.asInterface。
     */
    private static final Map<String, Method> AS_INTERFACE = new ConcurrentHashMap<>();
    /**
     * `<descriptor>` → 接口 Class（解析不到的用 {@link #MISSING} 占位，避免反复 Class.forName）。
     */
    private static final Map<String, Class<?>> INTERFACES = new ConcurrentHashMap<>();
    /**
     * 服务名 → 上一次见到的 binder 与它对应的 proxy。
     */
    private static final Map<String, Real> REALS = new ConcurrentHashMap<>();
    /**
     * {@code ConcurrentHashMap} 不收 null：用这个哨兵表示「解析失败」。
     */
    private static final Class<?> MISSING = NativeCalls.class;
    private static final Object[] EMPTY = new Object[0];

    private NativeCalls() {
    }

    /**
     * 按服务名代问真实服务。
     *
     * @param serviceName {@code ServiceManager} 里的名字（{@code "package"}、{@code "activity"} …）
     * @param methodName  AIDL 方法名
     * @param args        按<b>声明顺序</b>的实参；{@code out} 参数也要给一个可写的空对象
     *                    （{@code new Bundle()} 之类），真实 Proxy 会往里填
     * @return 真实服务的返回值
     * @throws Throwable 真实服务抛出的异常（已解包 {@link InvocationTargetException}）
     */
    public static Object call(String serviceName, String methodName, Object... args) throws Throwable {
        Real real = real(serviceName);
        if (real == null) {
            throw new IllegalStateException("no real binder for service " + serviceName);
        }
        return invoke(real, methodName, args);
    }

    /**
     * 同 {@link #call}，但把受检的 {@link Throwable} 包成 {@link RuntimeException} 抛出。
     *
     * <p>给 {@code beforeHook} 这类不能声明 {@code throws} 的调用点用，省掉每个 hook 里
     * 重复的 {@code catch (RuntimeException/Error/Throwable)} 包装。</p>
     */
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

    /**
     * 代问真实服务，任何失败都吞掉并返回 {@code null}。
     *
     * <p>给「真实服务抛异常时宁可回默认值」的 hook 用 —— 那些路径上把
     * {@code SecurityException} 冒到访客等于让应用崩掉，比少一个 hook 严重得多。</p>
     */
    public static Object callQuietly(String serviceName, String methodName, Object... args) {
        try {
            return call(serviceName, methodName, args);
        } catch (Throwable t) {
            Log.w(TAG, "real call " + serviceName + "/" + methodName + " failed", t);
            return null;
        }
    }

    /**
     * 已经拿到 binder 时直接代问（{@code IWindowSession} 这类没有命名服务的接口用）。
     */
    public static Object callOn(IBinder binder, String methodName, Object... args) throws Throwable {
        if (binder == null) {
            throw new IllegalStateException("null binder for " + methodName);
        }
        Real real = proxyOf(binder);
        return invoke(real, methodName, args);
    }

    /**
     * 取真实 binder（{@code ServiceManager} 未命中返回 null）。
     */
    public static IBinder binderOf(String serviceName) {
        Real real = real(serviceName);
        return real == null ? null : real.binder;
    }

    /**
     * 描述符 → 接口 {@code Class}。@hide 接口同样可用（framework 在 boot classpath）。
     * 拿不到返回 {@code null}，调用方应据此跳过登记而不是抛异常。
     */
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

    // ---------------------------------------------------------------- 内部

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
        // 服务刚被换掉 / 第一次见：重建 proxy。并发下可能有两个线程同时重建，结果等价。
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
            // 真实服务抛的异常：解包后原样往上冒，让 hook 自己决定降级还是记录。
            Throwable cause = e.getCause();
            throw cause != null ? cause : e;
        }
    }

    /**
     * 按名字 + 实参个数找方法。
     *
     * <p>AIDL <b>不允许同名重载</b>（aidl 编译器会直接报 "attempt to redefine method overloaded"），
     * 所以这里只需要「名字对上、参数个数对上」就够；个数也顺带对上是为了防 {@code $Stub$Proxy}
     * 里同名的本地便捷重载（例如 {@code IContentProvider.call} 有 String 版和
     * AttributionSource 版，AIDL 之外的手写接口也可能有）。</p>
     */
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
        // 参数类型对不上（例如 hook 传了 null，或传了子类实例）：同个数的方法就是它。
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

    /**
     * 一次真实往返的三件套：binder 身份 + proxy + 描述符。
     */
    private static final class Real {
        final IBinder binder;
        final Object proxy;

        Real(IBinder binder, Object proxy) {
            this.binder = binder;
            this.proxy = proxy;
        }
    }
}
