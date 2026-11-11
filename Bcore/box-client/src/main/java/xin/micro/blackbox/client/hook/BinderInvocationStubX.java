//
// Created by Micro 2026.7.18
//
package xin.micro.blackbox.client.hook;

import android.content.ComponentName;
import android.content.Intent;
import android.os.IBinder;
import android.os.IInterface;
import android.os.Parcel;
import android.os.Parcelable;
import android.util.Log;

import java.lang.reflect.Field;
import java.lang.reflect.InvocationHandler;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.plugins.PluginEvent;
import xin.micro.blackbox.client.plugins.PluginManager;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.share.process.ProcessCore;

/**
 * Binder 级代理基类：拦在调用方 {@code transact()} 上，按 {@code code → AIDL 方法名}
 * 查 {@link BinderMethodHook}。
 *
 * <p>与 {@link InvocationBridgeBinder}（拦在服务方 {@code onTransact}、对外暴露 dex 定义的
 * 真实 {@code Stub$Proxy}）不同，本类是<b>调用方</b>代理：它包装的是 {@code ServiceManager}
 * 里那个远程 binder 的 Java 代理，命中的事务在本地解码参数 → 跑 hook → 直接回写
 * {@code reply}，未命中的原样转发。适用于「纯 Java 调用方、不会被 native 反射调用」的服务
 * （见知识库 §3.3 硬规则）。</p>
 *
 * <p>本次维护修掉的五个结构性问题（都属于「hook 注册了但永远不生效」级别）：</p>
 *
 * <ol>
 *   <li><b>参数解码全错</b>：旧实现没有按 AIDL 的 {@code writeTypedObject} 语义跳过
 *       Parcelable 的 presence int，{@code ComponentName} 类参数整体错位 4 字节，末尾校验
 *       必然失败 → {@code getActivityInfo}/{@code getServiceInfo}/{@code getReceiverInfo}/
 *       {@code getProviderInfo} 这些「虚拟包内组件查询」长期静默退化成转发，也就是虚拟空间里
 *       查不到自己装着的应用组件。现在统一走 {@link AidlParcelCodec}。</li>
 *   <li><b>结果回写按运行时类型</b>：声明 {@code void} 的方法被写进一个多余 int，声明
 *       {@code List<String>} 的被写成 ParceledListSlice，客户端整条 reply 错位。现在按
 *       <b>方法声明类型</b>写。</li>
 *   <li><b>方法名表用 {@code TRANSACTION_*} 常量反推</b>，且只扫 {@code $Stub} 一个类；
 *       常量名与 AIDL 方法名并非总是一致，拿不到时整张表为空 → 所有 hook 静默失效。
 *       现在接口与 {@code $Stub} 两个类都扫，并对同名冲突以接口上那份为准。</li>
 *   <li><b>每个方法都反射 {@code getMethods()} 找目标方法</b>：一次 binder 事务一次全类扫描，
 *       在 {@code getPackageInfo} 这种每秒上百次的热路径上是纯浪费。现在 code→名字、
 *       名字→{@link Method}、hook 表全部预计算进 {@link ConcurrentHashMap}。</li>
 *   <li><b>解析会污染原始 Parcel</b>：旧实现直接在调用方的 {@code data} 上读，一旦解码中途
 *       抛异常，指针就留在乱掉的位置。现在解析走 {@code appendFrom} 出来的副本，原始事务
 *       （无论命中与否）都不受影响。</li>
 * </ol>
 *
 * <p>另外补上「事务异常语义」：hook 自己抛异常时旧实现返回 null，{@code transact()} 拿到
 * null 被拆箱成 {@code false}，调用方看到的是「事务失败」而不是一个明确的
 * {@code RemoteException}，各种库对这种半失败状态的处理并不一致（有的直接重试、有的静默吞）。
 * 现在按 AIDL 约定写 {@code writeException(e)}。</p>
 */
public abstract class BinderInvocationStubX implements IInjectHook {
    private static final String TAG = "BinderInvocationStubX";

    private final IBinder baseBinder;// Original
    private final IInterface baseInterface;// Original
    private final String interfaceStubPackageName;

    protected IBinder proxyBinder;
    protected IInterface proxyIInterface;

    private BinderProxy marshallingBinder;

    private final Map<String, BinderMethodHook> methodHookMap = new ConcurrentHashMap<>();

    /** code → 方法名。第一次 {@code transact} 时才构建。 */
    private volatile Map<Integer, String> mCodeToName;
    /** 方法名 → 接口上的 {@link Method}。 */
    private volatile Map<String, Method> mNameToMethod;

    // 必须提供一个asBinder有效的IInterface
    // @CallSuper
    public BinderInvocationStubX(IInterface baseInterface, String interfaceStubPackageName) {
        this.baseBinder = baseInterface.asBinder();
        this.baseInterface = baseInterface;
        this.interfaceStubPackageName = interfaceStubPackageName;

        // 怎么将代理好的IInterface & IBinder注入 和注入到哪里 不归此代码管
        // 最主要是将replace system service 为 proxyIBinder IInterface似乎不是那么重要
        this.proxyBinder = (IBinder) Proxy.newProxyInstance(baseBinder.getClass().getClassLoader(),
                MethodParameterUtils.getAllInterface(baseBinder.getClass()),
                new SmartBinderHandler(baseBinder, baseInterface, interfaceStubPackageName));

        this.proxyIInterface = (IInterface) Proxy.newProxyInstance(baseInterface.getClass().getClassLoader(),
                MethodParameterUtils.getAllInterface(baseInterface.getClass()),
                // 这里必须把 baseInterface 当作「未命中 Hook 时的转发目标」：hook 表由
                // 外层 BinderInvocationStubX 持有，IInterfaceHandler 只负责查表，
                // 查不到就原样转给原始对象，不能让 proxy 自己再绕回来。
                new IInterfaceHandler(baseInterface, proxyBinder));
    }

    // @CallSuper
    @Override
    public void injectHook() {
        // 插件可以处理Proxy 给予伪装等
        PluginManager.dispatchEvent(PluginEvent.ON_PREPARE_PROXY, proxyBinder.getClass(), baseBinder.getClass());
        PluginManager.dispatchEvent(PluginEvent.ON_PREPARE_PROXY, proxyIInterface.getClass(), baseInterface.getClass());
    }

    // ★★★ 智能 Binder 处理器 ★★★
    private class SmartBinderHandler implements InvocationHandler {
        private static final String TAG = "SmartBinderHandler";
        private final IBinder baseBinder;
        private final Object proxyInvocation; // IInterface 的代理?或原IInterface
        private final String interfaceStubPackageName;// eg. "android.content.pm.IPackageManager$Stub"

        SmartBinderHandler(IBinder target, Object proxyInvocation, String interfaceStubPackageName) {
            this.baseBinder = target;
            this.proxyInvocation = proxyInvocation;
            this.interfaceStubPackageName = interfaceStubPackageName;
        }

        @Override
        public Object invoke(Object proxy, Method method, Object[] args) throws Throwable {
            String methodName = method.getName();

            // ★★★ 拦截 transact ★★★
            if ("transact".equals(methodName)) {
                return onTransact((int) args[0], (Parcel) args[1], (Parcel) args[2], args,
                        method);
            }

            // ★ queryLocalInterface：返回 null，强制走远程 ★
            //
            // 返回 java.lang.reflect.Proxy 会被 native（JNI CallObjectMethod）直接调用，
            // ART CheckJNI 拿 Proxy 自己的 dex cache 去索引 shorty，签名对不上直接 abort
            // （见知识库 §3.3）。返回 null 后 IInterface.Stub.asInterface() 会正常构造
            // 真正的 IPackageManager$Stub$Proxy。
            if ("queryLocalInterface".equals(methodName)) {
                return null;
            }

            // 其余 IBinder 方法（isBinderAlive / pingBinder / linkToDeath / dump …）必须转给
            // 真正的 binder，不能转给 proxyInvocation（那是 IInterface，没有这些方法）。
            return invokeWithCause(method, baseBinder, args);
        }

        /**
         * 处理一次 {@code transact}。
         *
         * <p>绝不能返回 {@code null} —— 那是 {@code Boolean} 拆箱 NPE 或「事务失败」的伪信号；
         * 未命中的事务一律原样转发。</p>
         */
        private boolean onTransact(int code, Parcel data, Parcel reply, Object[] transactArgs,
                                   Method transactMethod) throws Throwable {
            final String methodCalled = getMethodNameFromCode(code);
            if (methodCalled == null) {
                // 不是已知的 AIDL 方法（厂商私有 code / 常量缺失）：原样转发。
                return forward(transactMethod, transactArgs, data);
            }

            BinderMethodHook hook = getHookMethod(methodCalled);
            if (hook == null || data == null) {
                return forward(transactMethod, transactArgs, data);
            }

            Method target = getTargetMethod(methodCalled);
            if (target == null) {
                return forward(transactMethod, transactArgs, data);
            }

            // 拦在「调用方 transact」上：data 的指针此刻停在末尾（参数已全部写完）。
            // 用副本读取，解析失败只会丢掉一个 hook，绝不会污染转发路径上的原始 Parcel。
            Object[] hookArgs;
            Parcel view = obtainReadView(data);
            try {
                hookArgs = AidlParcelCodec.decodeArgsAfterInterfaceToken(view, target);
            } finally {
                recycleReadView(view, data);
            }
            if (hookArgs == null) {
                // 编码对不上：宁可少一个 hook，也绝不改写事务。
                return forward(transactMethod, transactArgs, data);
            }

            Object result;
            try {
                result = hook.beforeHook(hookArgs);
                if (result == null && !hook.returnsNullResult()) {
                    // 未截断：真正调用远端，再用 afterHook 处理结果。
                    // 目标必须是 IInterface（proxyInvocation）：hook 拿到的是解码后的参数，
                    // 走一次真实的服务调用就能拿到正确结果与正确的缺失包异常。
                    result = invokeWithCause(target, proxyInvocation, hookArgs);
                    result = hook.afterHook(result, target);
                }
            } catch (Throwable t) {
                Throwable cause = t instanceof InvocationTargetException && t.getCause() != null
                        ? t.getCause() : t;
                Log.w(TAG, "hook " + methodCalled + " failed, reply with exception", cause);
                if (reply != null) {
                    reply.writeException(asException(cause));
                }
                return true;
            }

            if (reply == null) {
                // oneway 事务没有 reply Parcel。
                return true;
            }
            reply.writeNoException();
            AidlParcelCodec.writeResult(reply, target, result);
            return true;
        }

        /**
         * 原样转发未命中 / 解码失败的事务。
         *
         * <p>关于指针：{@code IPCThreadState::writeTransactionData()} 送出的长度是
         * {@code Parcel::ipcDataSize() == max(mDataSize, mDataPos)}，而缓冲区指针始终是
         * {@code mData}（即偏移 0），所以「把整个 buffer 从 0 开始发出去」才是 binder 的真实
         * 语义 —— 调用方把 dataPosition 推到末尾并不影响转发。这里仍然显式
         * {@code setDataPosition(0)}：一是把 {@code ipcDataSize()} 收敛回 {@code mDataSize}
         * （万一有调用方在末尾之后又写过东西），二是让转发路径的状态与解析路径一致，
         * 出问题时不必再猜指针在哪。</p>
         */
        private boolean forward(Method transactMethod, Object[] transactArgs, Parcel data)
                throws Throwable {
            if (data != null) {
                data.setDataPosition(0);
            }
            Object value;
            try {
                value = transactMethod.invoke(this.baseBinder, transactArgs);
            } catch (InvocationTargetException e) {
                Throwable cause = e.getCause();
                throw cause != null ? cause : e;
            }
            return !(value instanceof Boolean) || (Boolean) value;
        }

        /** 反射调用并拆掉 {@link InvocationTargetException} 外壳（保持原有异常语义）。 */
        private Object invokeWithCause(Method method, Object target, Object[] args)
                throws Throwable {
            try {
                return method.invoke(target, args);
            } catch (InvocationTargetException e) {
                Throwable cause = e.getCause();
                throw cause != null ? cause : e;
            }
        }
    }

    private class IInterfaceHandler implements InvocationHandler {
        private final IBinder proxyBinder;
        private final Object originalObject;

        public IInterfaceHandler(Object originalObject, IBinder proxyBinder) {
            this.proxyBinder = proxyBinder;
            this.originalObject = originalObject;
        }

        @Override
        public Object invoke(Object proxy, Method method, Object[] args) throws Throwable {
            String methodName = method.getName();
            if ("asBinder".equals(methodName)) {
                return proxyBinder;
            }
            // Ported behaviour from ClassInvocationStub: hooks must also apply to the
            // IInterface path (ApplicationPackageManager.mPM), not only to transact() on the
            // proxy binder.
            BinderMethodHook hook = getHookMethod(methodName);
            if (hook != null) {
                Object early = hook.beforeHook(args);
                if (early != null || hook.returnsNullResult()) {
                    return early;
                }
                return hook.afterHook(invokeOriginal(method, args), method);
            }
            return invokeOriginal(method, args);
        }

        private Object invokeOriginal(Method method, Object[] args) throws Throwable {
            try {
                return method.invoke(originalObject, args);
            } catch (InvocationTargetException e) {
                Throwable cause = e.getCause();
                throw cause != null ? cause : e;
            }
        }
    }

    // ---------------------------------------------------------------- 编解码辅助

    /**
     * 取一个「从 0 开始读」的 Parcel 副本。
     *
     * <p>直接改调用方 {@code data} 的指针再还原也能工作，但一旦解码过程中抛异常（超长、
     * 类型不匹配），指针会留在乱掉的位置，随后的转发就会送出一份残缺事务。这里复制一份
     * 只读视图，出错只会丢掉一个 hook。</p>
     *
     * <p>复制成本是一次 memcpy：这些方法的事务体通常只有几十到几百字节，远低于「解码失败
     * 导致转发错位」的排障成本；而且只有<b>命中 hook 表</b>的事务才会走到这里。</p>
     */
    private static Parcel obtainReadView(Parcel data) {
        final int size = data.dataSize();
        Parcel view = Parcel.obtain();
        try {
            view.appendFrom(data, 0, size);
            view.setDataPosition(0);
            return view;
        } catch (Throwable t) {
            // 极端情况（dataSize 异常 / Parcel 池耗尽）：退化成直接读原 Parcel。
            view.recycle();
            data.setDataPosition(0);
            return data;
        }
    }

    private static void recycleReadView(Parcel view, Parcel original) {
        if (view == original) {
            return;
        }
        try {
            view.recycle();
        } catch (Throwable ignored) {
            // ignore
        }
    }

    private static Exception asException(Throwable cause) {
        if (cause instanceof Exception) {
            return (Exception) cause;
        }
        return new RuntimeException(cause);
    }

    // ---------------------------------------------------------------- 方法名 / 方法表

    private String getMethodNameFromCode(int code) {
        Map<Integer, String> map = mCodeToName;
        if (map == null) {
            synchronized (this) {
                map = mCodeToName;
                if (map == null) {
                    map = buildCodeToName();
                    mCodeToName = map;
                }
            }
        }
        return map.get(code);
    }

    /**
     * {@code code → AIDL 方法名}。
     *
     * <p>AIDL 生成代码里事务号就是 {@code FIRST_CALL_TRANSACTION + 方法在接口里的声明顺序}，
     * 但同时会生成 {@code TRANSACTION_<方法名（全大写）>} 常量。反射扫常量是最直接的映射，
     * 唯一的问题是「常量名不总是与 AIDL 方法名完全一致」以及「有的 ROM 把常量放在接口上、
     * 有的放在 {@code $Stub} 上」。所以两个类都扫，同名冲突时以接口上那份为准（接口上的
     * 常量一定来自 AIDL 生成代码）。</p>
     */
    private Map<Integer, String> buildCodeToName() {
        Map<Integer, String> map = new HashMap<>();
        Class<?> stubClass = loadClass(interfaceStubPackageName);
        Class<?> interfaceClass = loadClass(stripStubSuffix(interfaceStubPackageName));
        Class<?>[] owners = {stubClass, interfaceClass};
        for (Class<?> owner : owners) {
            if (owner == null) {
                continue;
            }
            for (Field field : owner.getDeclaredFields()) {
                String fieldName = field.getName();
                if (!fieldName.startsWith("TRANSACTION_") || field.getType() != int.class) {
                    continue;
                }
                try {
                    field.setAccessible(true);
                    int code = field.getInt(null);
                    String name = lowerFirst(fieldName.substring("TRANSACTION_".length()));
                    String previous = map.get(code);
                    if (previous == null || owner == interfaceClass) {
                        map.put(code, name);
                    }
                } catch (Throwable ignored) {
                    // 常量取不到（R8 改名 / 非静态）：跳过
                }
            }
        }
        if (map.isEmpty()) {
            Log.w(TAG, "no TRANSACTION_* constants found on " + interfaceStubPackageName
                    + ", binder hooks of this stub are disabled");
        }
        return Collections.unmodifiableMap(map);
    }

    private Method getTargetMethod(String methodName) {
        if (methodName == null) {
            return null;
        }
        Map<String, Method> map = mNameToMethod;
        if (map == null) {
            synchronized (this) {
                map = mNameToMethod;
                if (map == null) {
                    map = buildNameToMethod();
                    mNameToMethod = map;
                }
            }
        }
        return map.get(methodName);
    }

    private Map<String, Method> buildNameToMethod() {
        Map<String, Method> map = new HashMap<>();
        Class<?> interfaceClass = loadClass(stripStubSuffix(interfaceStubPackageName));
        if (interfaceClass == null) {
            return Collections.unmodifiableMap(map);
        }
        for (Method method : interfaceClass.getMethods()) {
            String name = method.getName();
            Method existing = map.get(name);
            // 同名重载：选「参数最少」的那个。AIDL 生成代码里重载极少，hook 只按名查，
            // 选一个可调用的签名做参数解码模板是最稳的降级。
            if (existing == null || method.getParameterCount() < existing.getParameterCount()) {
                method.setAccessible(true);
                map.put(name, method);
            }
        }
        return Collections.unmodifiableMap(map);
    }

    /** 有就返回 BinderMethodHook 没有就返回 null。 */
    private BinderMethodHook getHookMethod(String methodName) {
        if (methodName == null) {
            return null;
        }
        BinderMethodHook methodHook = methodHookMap.get(methodName);
        if (methodHook == null || !methodHook.isEnable()) {
            return null;
        }
        return methodHook;
    }

    private static Class<?> loadClass(String name) {
        if (name == null) {
            return null;
        }
        try {
            return Class.forName(name);
        } catch (Throwable ignored) {
            return null;
        }
    }

    private static String stripStubSuffix(String name) {
        if (name != null && name.endsWith("$Stub")) {
            return name.substring(0, name.length() - "$Stub".length());
        }
        return name;
    }

    private static String lowerFirst(String name) {
        if (name == null || name.isEmpty()) {
            return name;
        }
        return Character.toLowerCase(name.charAt(0)) + name.substring(1);
    }

    // ---------------------------------------------------------------- 注入辅助

    protected void replaceSystemService(String name) {
        replaceSystemService(name, getMarshallingBinder());
    }

    /**
     * proxyBinder 只是 implements IBinder 的动态代理，不是 android.os.Binder，
     * 直接放进 Parcel 会被序列化成 null（见 BinderProxy 注释）。这里统一换成
     * 真正的 Binder 外壳。
     *
     * <p>
     * local 故意传 null：本类原来的 SmartBinderHandler 对 queryLocalInterface
     * 就是返回 null（“强制走远程”），这样 IInterface.Stub.asInterface() 才会构造出
     * 真正的 IPackageManager$Stub$Proxy 这类实现类。若在这里返回 java.lang.reflect.Proxy，
     * native（JNI CallObjectMethod）调用它时会被 ART CheckJNI 判定签名不匹配而直接
     * abort（"the return type of CallObjectMethod does not match ..."）。
     */
    protected IBinder getMarshallingBinder() {
        if (marshallingBinder == null) {
            marshallingBinder = new BinderProxy(proxyBinder, null);
        }
        return marshallingBinder;
    }

    protected void replaceSystemService(String name, IBinder binder) {
        Map<String, IBinder> services = ServiceManager.sCache.get();
        if (services == null) {
            Log.w(TAG, "ServiceManager.sCache is null, cannot replace " + name);
            return;
        }
        services.put(name, binder);
    }

    // 添加method Hook
    protected void addMethodHook(String methodName, BinderMethodHook hook) {
        if (methodName != null && hook != null) {
            methodHookMap.put(methodName, hook);
        }
    }

    /**
     * 批量注册：{@code hook} 会挂到每一个给定的方法名上。
     *
     * <p>要求 hook 本身无状态（大多数「包名/uid 改写」类 hook 都是）。对有状态的 hook
     * （例如需要 {@code ThreadLocal} 缓存参数做 afterHook 的），请逐个 {@code new}。</p>
     */
    protected void addMethodHooks(BinderMethodHook hook, String... names) {
        if (names == null) {
            return;
        }
        for (String name : names) {
            addMethodHook(name, hook);
        }
    }

    /** 撤销注册（供子类在特定 ROM 上按版本条件关掉某些 hook）。 */
    protected void removeMethodHook(String methodName) {
        if (methodName != null) {
            methodHookMap.remove(methodName);
        }
    }

    /** 当前进程的访客包名；不可用时返回宿主包名。 */
    protected static String guestPackageName() {
        String guest = BClient.getVPackageName();
        return guest != null ? guest : ProcessCore.getInstance().getHostPackageName();
    }

    /** 便捷：给出参数里的第一个 String（供子类的 hook 复用）。 */
    protected static String firstString(Object[] args) {
        if (args == null) {
            return null;
        }
        for (Object arg : args) {
            if (arg instanceof String && !((String) arg).isEmpty()) {
                return (String) arg;
            }
        }
        return null;
    }

    /** 便捷：给出参数里的第一个 {@link ComponentName}。 */
    protected static ComponentName firstComponent(Object[] args) {
        if (args == null) {
            return null;
        }
        for (Object arg : args) {
            if (arg instanceof ComponentName) {
                return (ComponentName) arg;
            }
        }
        return null;
    }

    /** 便捷：给出参数里的第一个 {@link Intent}。 */
    protected static Intent firstIntent(Object[] args) {
        if (args == null) {
            return null;
        }
        for (Object arg : args) {
            if (arg instanceof Intent) {
                return (Intent) arg;
            }
        }
        return null;
    }

    /** 便捷：把 flags 参数（可能是 Integer 或 Long）统一成 long。 */
    protected static long flagsOf(Object arg) {
        if (arg instanceof Long) {
            return (Long) arg;
        }
        if (arg instanceof Integer) {
            return ((Integer) arg).longValue();
        }
        return 0L;
    }

    /** 便捷：参数里的第一个 List（已从 ParceledListSlice 解包）。 */
    protected static List<?> firstList(Object[] args) {
        if (args == null) {
            return null;
        }
        for (Object arg : args) {
            if (arg instanceof List) {
                return (List<?>) arg;
            }
        }
        return null;
    }

    /** 便捷：参数里是否含有指定类型的实例。 */
    protected static boolean hasArg(Object[] args, Class<?> type) {
        if (args == null) {
            return false;
        }
        for (Object arg : args) {
            if (type.isInstance(arg)) {
                return true;
            }
        }
        return false;
    }

    /** 便捷：{@code Parcelable} 参数的类型名（调试用）。 */
    protected static String parcelableName(Object arg) {
        return arg instanceof Parcelable ? arg.getClass().getName() : String.valueOf(arg);
    }
}
