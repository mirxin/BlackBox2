//
// Created by Micro 2026.7.18
//
package xin.micro.blackbox.client.hook.base;

// import androidx.annotation.CallSuper;

import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.os.IBinder;
import android.os.IInterface;
import android.os.Parcel;
import android.os.RemoteException;
import android.util.Log;
import android.os.Parcelable;

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;

import java.io.FileDescriptor;
import java.lang.reflect.InvocationHandler;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import java.lang.reflect.Field;
import java.util.Map;
import java.util.HashMap;
import java.util.List;
import java.util.Arrays;

import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.IInjectHook;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

public abstract class BinderInvocationStubX implements IInjectHook {
    private final IBinder baseBinder;// Original
    private final IInterface baseInterface;// Original
    private final String interfaceStubPackageName;

    protected IBinder proxyBinder;
    protected IInterface proxyIInterface;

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
                new IInterfaceHandler(baseInterface, proxyBinder));// TODO: handler ori:this(classIVstub)
    }

    // @CallSuper
    @Override
    public void injectHook() {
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
            Log.d(TAG, "CALLED METHOD NAME : "+methodName);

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
                result = methodHook.afterHook(result);
                // 4. 调用远程方法
                return result;

            } catch (Exception e) {
                Log.e(TAG, "Error invoking method: " + methodName, e);
                return null;
            }
        }

        // 从 Parcel 解析参数
        private Object[] parseParamsFromParcel(String methodName, Class<?>[] paramTypes, Parcel data) {
            try {
                // 保存当前位置
                int savedPos = data.dataPosition();

                // 读取接口描述符（跳过）
                data.readString();

                // 根据方法名解析参数
                Object[] args = new Object[paramTypes.length];
                for (int i = 0; i < paramTypes.length; i++) {
                    Class<?> type = paramTypes[i];
                    args[i] = readValueFromParcel(data, type);
                }

                // 恢复位置（很重要！因为调用方可能还需要使用 data）
                // 但是我们已经读取了参数，后续不再使用 data
                // 所以不需要恢复

                return args;

            } catch (Exception e) {
                Log.e(TAG, "Error parsing params for: " + methodName, e);
                return null;
            }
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
        private void writeResultToParcel(Parcel reply, Object result) throws Exception {
            if (result == null) {
                reply.writeInt(0);
                return;
            }
            reply.writeInt(1);

            if (result instanceof ApplicationInfo) {
                ((ApplicationInfo) result).writeToParcel(reply, 0);
                return;
            }

            if (result instanceof Parcelable) {
                ((Parcelable) result).writeToParcel(reply, 0);
                return;
            }

            // 处理 List
            if (result instanceof List) {
                // 使用 ParceledListSlice 或简单写入
                writeListToParcel(reply, (List<?>) result);
                return;
            }

            // 基本类型
            if (result instanceof String) {
                reply.writeString((String) result);
                return;
            }
            if (result instanceof Integer) {
                reply.writeInt((Integer) result);
                return;
            }
            // ...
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
            // Log.d("ABCD", "CALLED METHOD NAME : "+methodName);
            if (method.getName().equals("asBinder")) {
                return proxyBinder;
            }
            try {
                return method.invoke(originalObject, args);
            } catch (Throwable e) {
                throw e.getCause();
            }
        }
    }

    protected void replaceSystemService(String name) {
        Map<String, IBinder> services = ServiceManager.sCache.get();
        services.put(name, proxyBinder);
    }

    protected void replaceSystemService(String name, IBinder binder) {
        Map<String, IBinder> services = ServiceManager.sCache.get();
        services.put(name, binder);
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    // 添加method Hook
    protected void addMethodHook(String methodName, BinderMethodHook hook) {
        methodHookMap.put(methodName, hook);
    }
}
