//
// Created by Micro 2026.7.18
//
package xin.micro.blackbox.client.hook;

// import androidx.annotation.CallSuper;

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
import java.util.HashMap;
import java.util.List;
import java.util.Map;

import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderProxy;
import xin.micro.blackbox.client.hook.IInjectHook;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.client.plugins.PluginEvent;
import xin.micro.blackbox.client.plugins.PluginManager;

public abstract class BinderInvocationStubX implements IInjectHook {
    private final IBinder baseBinder;// Original
    private final IInterface baseInterface;// Original
    private final String interfaceStubPackageName;

    protected IBinder proxyBinder;
    protected IInterface proxyIInterface;

    private BinderProxy marshallingBinder;

    private final Map<String, BinderMethodHook> methodHookMap = new HashMap<>();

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
                // 这里必须把 baseInterface 当作“未命中 Hook 时的转发目标”：hook 表由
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
        private boolean cacheInitialized = false;
        private HashMap<Integer, String> methodNameCache = new HashMap<>();
        private final String interfaceStubPackageName;// eg. "android.content.pm.IPackageManager$Stub"

        SmartBinderHandler(IBinder target, Object proxyInvocation, String interfaceStubPackageName) {
            this.baseBinder = target;
            this.proxyInvocation = proxyInvocation;
            this.interfaceStubPackageName = interfaceStubPackageName;
        }

        @Override
        public Object invoke(Object proxy, Method method, Object[] args) throws Throwable {
            String methodName = method.getName();
            Log.d(TAG, "CALLED METHOD NAME : " + methodName);

            // ★★★ 拦截 transact ★★★
            if ("transact".equals(methodName)) {
                int code = (int) args[0];
                Parcel data = (Parcel) args[1];
                Parcel reply = (Parcel) args[2];
                int flags = (int) args[3];

                // ★ 获取方法名（从 TRANSACTION_ 常量解析）
                String methodCalled = getMethodNameFromCode(code);
                Log.d(TAG, "transact: code=" + code + " (" + methodCalled + ")");

                // ★★★ 判断是否需要 Hook ★★★
                BinderMethodHook methodHook = getHookMethod(methodCalled);
                if (methodHook != null) {
                    Log.i(TAG, "★★★★★ Smart hook: " + methodCalled);

                    // ★★★ 核心技巧：通过反射调用 IPackageManager 的方法 ★★★
                    // 1. 创建一个新的 Parcel 来解析参数（但不直接操作原始 Parcel）
                    // 2. 通过 proxyInvocation 调用对应方法
                    // 3. 将结果写入 reply

                    Object result = invokeMethodOnProxy(methodCalled, data, methodHook);
                    if (result != null) {
                        // 写入成功结果
                        reply.writeNoException();// 代替应答 即return
                        writeResultToParcel(reply, result);
                        return true;
                    }
                }

                // 不需要 Hook 的方法，转发给原始 Binder
                return method.invoke(this.baseBinder, args);
            }

            // ★ queryLocalInterface：返回 null，强制走远程
            if ("queryLocalInterface".equals(methodName)) {
                return null;
            }

            return method.invoke(this.baseBinder, args);
        }

        // 通过反射调用 Proxy 的方法
        private Object invokeMethodOnProxy(String methodName, Parcel data, BinderMethodHook methodHook)
                throws Exception {
            try {
                // 1. 获取方法
                Method[] methods = proxyInvocation.getClass().getMethods();
                Method targetMethod = null;
                for (Method m : methods) {
                    if (m.getName().equals(methodName)) {
                        targetMethod = m;
                        break;
                    }
                }

                if (targetMethod == null) {
                    Log.w(TAG, "Method not found: " + methodName);
                    return null;
                }

                // 2. ★★★ 从 Parcel 解析参数 ★★★
                // 这里只解析我们关心的方法，降低复杂度
                Object[] args = parseParamsFromParcel(methodName, targetMethod.getParameterTypes(), data);
                if (args == null) {
                    return null;
                }
                // Log.i("Microx", "xxx " + Arrays.toString(args));

                // MethodName和Arg到手
                // hook逻辑
                Object result = methodHook.beforeHook(args);
                if (result != null) {
                    return result;
                }
                result = targetMethod.invoke(proxyInvocation, args);// call ori
                result = methodHook.afterHook(result, targetMethod);
                // 4. 调用远程方法
                return result;

            } catch (Exception e) {
                Log.e(TAG, "Error invoking method: " + methodName, e);
                return null;
            }
        }

        /**
         * 解析事务参数。这里有两个必须同时处理的坑：
         *
         * <p><b>坑一：起始位置。</b>本方法是拦在<b>调用方</b>的 {@code transact()} 上的，
         * 此时 {@code data} 里 {@code writeInterfaceToken()} 与所有参数都已经写完，
         * 数据指针正停在末尾（{@code dataPosition() == dataSize()}）。旧代码直接从这里
         * 开始读，读到的永远是越界后的空值，所以 Hook 虽然“命中”了，参数却全错。
         * 必须先把指针挪回 0，读完再还原成进入时的位置，否则未命中的事务转发出去时
         * Parcel 已经不是原作的样子。</p>
         *
         * <p><b>坑二：事务头长度。</b>{@code Parcel::writeInterfaceToken()}
         * （frameworks/native/libs/binder/Parcel.cpp）在非 RPC 事务里会先写三个 int32：
         *
         * <pre>
         *   [0] IPCThreadState::getStrictModePolicy() | STRICT_MODE_PENALTY_GATHER
         *   [1] getCallingWorkSourceUid()（不传播 WorkSource 时是 kUnsetWorkSource）
         *   [2] kHeader = B_PACK_CHARS('S','Y','S','T')
         * </pre>
         *
         * 之后才是 {@code writeString16(描述符)}。旧代码只读一次 {@code readString()}，
         * 等于把第一个 int32 当长度去读字符串，位置又错开 12 字节。
         *
         * <p>两种编码（3 个 int 头 / 纯 String16，后者出现在 RPC 与直接构造 Parcel 的
         * 场景）都试一遍，并用“解析完必须正好读到 dataSize”做校验；都不匹配就返回
         * null，由调用方退化成纯转发，绝不会吞掉或改写事务。
         */
        private Object[] parseParamsFromParcel(String methodName, Class<?>[] paramTypes, Parcel data) {
            final int enterPos = data.dataPosition();
            final int end = data.dataSize();
            final int[] headerInts = {3, 0};
            for (int headerCount : headerInts) {
                data.setDataPosition(0);
                try {
                    for (int i = 0; i < headerCount; i++) {
                        data.readInt();
                    }
                    // 接口描述符（读出来即跳过）：长度 int32 + UTF-16 字符 + 补齐。
                    data.readString();
                    Object[] args = new Object[paramTypes.length];
                    for (int i = 0; i < paramTypes.length; i++) {
                        args[i] = readValueFromParcel(data, paramTypes[i]);
                    }
                    if (data.dataPosition() == end) {
                        data.setDataPosition(enterPos);
                        return args;
                    }
                } catch (Exception e) {
                    // 换一种头长度再试
                }
            }
            data.setDataPosition(enterPos);
            Log.w(TAG, "cannot decode args of " + methodName + " (header/arg mismatch), skip hook");
            return null;
        }

        // 从 Parcel 读取值
        private Object readValueFromParcel(Parcel data, Class<?> type) {
            if (type == String.class) {
                return data.readString();
            }
            if (type == int.class || type == Integer.class) {
                return data.readInt();
            }
            if (type == long.class || type == Long.class) {
                return data.readLong();
            }
            if (type == boolean.class || type == Boolean.class) {
                return data.readInt() != 0;
            }
            if (type == float.class || type == Float.class) {
                return data.readFloat();
            }
            if (type == double.class || type == Double.class) {
                return data.readDouble();
            }
            if (Intent.class.isAssignableFrom(type)) {
                return Intent.CREATOR.createFromParcel(data);
            }
            if (ComponentName.class.isAssignableFrom(type)) {
                return ComponentName.CREATOR.createFromParcel(data);
            }
            // 其他 Parcelable
            try {
                Method creator = (Method) type.getField("CREATOR").get(null);
                Method createFromParcel = creator.getClass().getMethod("createFromParcel", Parcel.class);
                return createFromParcel.invoke(creator, data);
            } catch (Exception e) {
                Log.w(TAG, "Cannot parse type: " + type.getName());
                return null;
            }
        }

        // ★ 写入结果到 Parcel
        // The previous implementation wrote an unconditional presence int before every
        // result,
        // which corrupted primitive/String returns (the caller read that int as the
        // value). The
        // AIDL return value is now written according to its runtime type.
        private void writeResultToParcel(Parcel reply, Object result) throws Exception {
            if (result == null) {
                reply.writeInt(0);
                return;
            }
            if (result instanceof Boolean) {
                reply.writeInt(((Boolean) result) ? 1 : 0);
                return;
            }
            if (result instanceof Integer) {
                reply.writeInt((Integer) result);
                return;
            }
            if (result instanceof Long) {
                reply.writeLong((Long) result);
                return;
            }
            if (result instanceof Float) {
                reply.writeFloat((Float) result);
                return;
            }
            if (result instanceof Double) {
                reply.writeDouble((Double) result);
                return;
            }
            if (result instanceof String) {
                reply.writeString((String) result);
                return;
            }
            if (result instanceof byte[]) {
                reply.writeByteArray((byte[]) result);
                return;
            }
            if (result instanceof int[]) {
                reply.writeIntArray((int[]) result);
                return;
            }
            if (result instanceof long[]) {
                reply.writeLongArray((long[]) result);
                return;
            }
            if (result instanceof String[]) {
                reply.writeStringArray((String[]) result);
                return;
            }
            if (result instanceof Parcelable) {
                reply.writeInt(1);
                ((Parcelable) result).writeToParcel(reply, 0);
                return;
            }
            // 处理 List -> ParceledListSlice (writeTypedObject-style presence + slice)
            if (result instanceof List) {
                reply.writeInt(1);
                writeListToParcel(reply, (List<?>) result);
                return;
            }
            // Fallback: writeValue handles most remaining Parcelable/Serializable types.
            reply.writeValue(result);
        }

        private void writeListToParcel(Parcel reply, List<?> list) throws Exception {
            try {
                Class<?> sliceClass = Class.forName("android.content.pm.ParceledListSlice");
                Object slice = sliceClass.getConstructor(List.class).newInstance(list);
                Method writeToParcel = sliceClass.getMethod("writeToParcel", Parcel.class, int.class);
                writeToParcel.invoke(slice, reply, 0);
            } catch (Exception e) {
                // 降级：直接写入
                reply.writeInt(list.size());
                for (Object item : list) {
                    if (item instanceof Parcelable) {
                        ((Parcelable) item).writeToParcel(reply, 0);
                    }
                }
            }
        }

        // ★★★ 方法名缓存 ★★★
        private String getMethodNameFromCode(int code) {
            if (!cacheInitialized) {
                initMethodNameCache();
            }
            String name = methodNameCache.get(code);
            return name != null ? name : "unknown_" + code;
        }

        // 核心要点 从参数中解析要调用的方法名
        private synchronized void initMethodNameCache() {
            if (cacheInitialized)
                return;
            try {
                Class<?> stubClass = Class.forName(interfaceStubPackageName);
                for (Field field : stubClass.getDeclaredFields()) {
                    if (field.getName().startsWith("TRANSACTION_") && field.getType() == int.class) {
                        field.setAccessible(true);
                        int code = field.getInt(null);
                        String name = field.getName().substring("TRANSACTION_".length());
                        name = Character.toLowerCase(name.charAt(0)) + name.substring(1);
                        methodNameCache.put(code, name);
                    }
                }
                cacheInitialized = true;
                Log.d(TAG, "Cached " + methodNameCache.size() + " methods");
            } catch (Exception e) {
                Log.e(TAG, "Failed to init cache", e);
                cacheInitialized = true;
            }
        }

        // 有就返回BinderMethodHook 没有就返回null
        private BinderMethodHook getHookMethod(String methodName) {
            if (methodName == null)
                return null;
            BinderMethodHook methodHook = methodHookMap.get(methodName);
            if (methodHook == null || !methodHook.isEnable()) {
                return null;
            }
            return methodHook;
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
            // IInterface
            // path (ApplicationPackageManager.mPM), not only to transact() on the proxy
            // binder.
            BinderMethodHook hook = methodHookMap.get(methodName);
            if (hook != null && hook.isEnable()) {
                Object early = hook.beforeHook(args);
                if (early != null) {
                    return early;
                }
                Object result = method.invoke(originalObject, args);
                return hook.afterHook(result, method);
            }
            try {
                return method.invoke(originalObject, args);
            } catch (InvocationTargetException e) {
                Throwable cause = e.getCause();
                throw cause != null ? cause : e;
            }
        }
    }

    protected void replaceSystemService(String name) {
        Map<String, IBinder> services = ServiceManager.sCache.get();
        services.put(name, getMarshallingBinder());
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
        services.put(name, binder);
    }

    // 添加method Hook
    protected void addMethodHook(String methodName, BinderMethodHook hook) {
        methodHookMap.put(methodName, hook);
    }
}
