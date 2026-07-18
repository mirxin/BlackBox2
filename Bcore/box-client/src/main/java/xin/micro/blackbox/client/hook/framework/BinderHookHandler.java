package xin.micro.blackbox.client.hook.framework;

import android.os.IBinder;
import android.os.Binder;
import android.os.IInterface;
import android.os.Parcel;
import android.os.RemoteException;
import android.util.Log;

import java.lang.reflect.InvocationHandler;
import java.lang.reflect.Method;
import java.util.HashMap;

/**
 * Binder钩子处理器 - 处理IPackageManager的方法调用
 * 支持动态解析transaction code到方法名的映射
 */
public class BinderHookHandler implements InvocationHandler {
    private static final String TAG = "BinderHookHandler";

    private Object mBasePm;
    private Object mProxyPm;
    private IBinder mBaseBinder;

    public BinderHookHandler(Object basePm,Object proxyPm, IBinder baseBinder) {
        mBasePm = basePm;
        mProxyPm = proxyPm;
        mBaseBinder = baseBinder;
    }

    @Override
    public Object invoke(Object proxy, Method method, Object[] args) throws Throwable {
        String methodName = method.getName();

        try {
            // 处理IBinder接口的方法
            if (method.getDeclaringClass() == IBinder.class) {
                return handleBinderMethod(method, args);
            }

            // 特殊处理asBinder方法
            if ("asBinder".equals(methodName)) {
                Log.d(TAG, "asBinder called, returning proxy");
                return proxy; // 返回代理对象本身作为Binder
            }

            // 记录方法调用（调试用）
            if (shouldLogMethod(methodName)) {
                Log.d(TAG, "IPackageManager method: " + methodName +
                        ", args count: " + (args != null ? args.length : 0));
            }

            // 调用原始方法
            Object result = method.invoke(mBasePm, args);

            // 处理返回值（如果需要）
            return result;

        } catch (Throwable e) {
            Log.e(TAG, "Error in method: " + methodName, e);
            throw e.getCause() != null ? e.getCause() : e;
        }
    }

    private Object handleBinderMethod(Method method, Object[] args) throws Throwable {
        String methodName = method.getName();

        switch (methodName) {
            case "transact": {
                int code = (int) args[0];
                Parcel data = (Parcel) args[1];
                Parcel reply = (Parcel) args[2];
                int flags = (int) args[3];

                // 动态学习方法名
                learnMethodName(code, data);

                String methodCalled = getMethodNameFromCode(code);
                Log.d(TAG, "transact intercepted, code: " + code + " (" + methodCalled + ")");

                // 可以在这里添加特定方法的拦截逻辑 需要自行处理data 更加建议使用代理的
                // ((IBinder) mProxyPm).onTramsact
                // 调用原始transact
                return ((IBinder) mProxyPm).transact(code, data, reply, flags);//TODO: 尝试代理这个mBaseBinder->proxyBinder 以简化hook
            }

            case "queryLocalInterface": {
                String descriptor = (String) args[0];
                Log.d(TAG, "queryLocalInterface: " + descriptor);

                // 返回远程代理对象，强制走transact通道
                return new RemoteBinderProxy(mBaseBinder, mBasePm);

                // return mBaseBinder.queryLocalInterface(descriptor);
            }

            case "getInterfaceDescriptor":
            case "isBinderAlive":
            case "pingBinder":
            case "linkToDeath":
            case "unlinkToDeath":
            case "dump":
            case "dumpAsync":
                return method.invoke(mBaseBinder, args);

            default:
                Log.d(TAG, "Unknown IBinder method: " + methodName);
                return method.invoke(mBaseBinder, args);
        }
    }

    private boolean shouldLogMethod(String methodName) {
        // 避免日志过多，只记录重要方法
        return methodName.startsWith("get") ||
                methodName.startsWith("query") ||
                methodName.startsWith("resolve") ||
                methodName.contains("Info");
    }

    // 缓存方法名映射，避免重复反射
    private static HashMap<Integer, String> sMethodNameCache = new HashMap<>();
    private static boolean sCacheInitialized = false;

    private String getMethodNameFromCode(int code) {
        // 如果缓存未初始化，先初始化
        if (!sCacheInitialized) {
            initMethodNameCache();
        }

        // 从缓存中获取
        String methodName = sMethodNameCache.get(code);
        if (methodName != null) {
            return methodName;
        }

        return "unknown_method_" + code;
    }

    /**
     * 初始化方法名缓存 - 通过反射动态获取
     */
    private synchronized void initMethodNameCache() {
        if (sCacheInitialized)
            return;

        try {
            // 方法1：通过IPackageManager.Stub类中的TRANSACTION_常量
            Class<?> stubClass = Class.forName("android.content.pm.IPackageManager$Stub");
            java.lang.reflect.Field[] fields = stubClass.getDeclaredFields();

            for (java.lang.reflect.Field field : fields) {
                String fieldName = field.getName();
                if (fieldName.startsWith("TRANSACTION_")) {
                    int modifiers = field.getModifiers();
                    if (java.lang.reflect.Modifier.isStatic(modifiers) &&
                            field.getType() == int.class) {

                        field.setAccessible(true);
                        int code = field.getInt(null);
                        String methodName = fieldName.substring("TRANSACTION_".length());

                        // 转换首字母小写
                        if (methodName.length() > 0) {
                            methodName = Character.toLowerCase(methodName.charAt(0)) +
                                    methodName.substring(1);
                        }

                        sMethodNameCache.put(code, methodName);
                        Log.d(TAG, "Mapped code " + code + " -> " + methodName);
                    }
                }
            }

            // 如果通过常量获取失败，尝试方法2：通过AIDL接口描述
            if (sMethodNameCache.isEmpty()) {
                initFromInterfaceDescriptor();
            }

            sCacheInitialized = true;
            Log.d(TAG, "Method name cache initialized with " + sMethodNameCache.size() + " entries");

        } catch (Exception e) {
            Log.e(TAG, "Failed to initialize method name cache", e);
            sCacheInitialized = true; // 即使失败也标记为已初始化，避免重复尝试
        }
    }

    /**
     * 备用方案：通过接口描述符动态解析
     */
    private void initFromInterfaceDescriptor() {
        try {
            // 获取接口描述符
            String descriptor = mBaseBinder.getInterfaceDescriptor();
            if (descriptor == null)
                return;

            // 通过Binder对象获取接口的本地代理
            IInterface iInterface = mBaseBinder.queryLocalInterface(descriptor);
            if (iInterface == null)
                return;

            // 获取接口的所有方法
            java.lang.reflect.Method[] methods = iInterface.getClass().getDeclaredMethods();

            // 注意：无法直接获取transaction code，但可以记录方法顺序
            // 在实际调用时，可以通过观察参数来推断
            for (int i = 0; i < methods.length; i++) {
                java.lang.reflect.Method method = methods[i];
                // transaction code通常从1开始，按照方法声明顺序
                sMethodNameCache.put(i + 1, method.getName());
            }

        } catch (Exception e) {
            Log.e(TAG, "Failed to init from interface descriptor", e);
        }
    }

    /**
     * 在transact时动态学习并缓存方法名
     * 可以在transact方法中调用此函数
     */
    private void learnMethodName(int code, Parcel data) {
        if (sMethodNameCache.containsKey(code))
            return;

        try {
            // 尝试从Parcel中读取方法调用信息
            data.setDataPosition(0);
            String methodHint = null;

            // 常见的模式：第一个字符串可能是方法名或接口描述符
            if (data.dataSize() > 4) {
                int pos = data.dataPosition();
                try {
                    methodHint = data.readString();
                } catch (Exception e) {
                    // ignore
                } finally {
                    data.setDataPosition(pos);
                }
            }

            if (methodHint != null && !methodHint.isEmpty()) {
                sMethodNameCache.put(code, "possible_" + methodHint);
                Log.d(TAG, "Learned possible method name for code " + code + ": " + methodHint);
            }
        } catch (Exception e) {
            // ignore
        }
    }
}
