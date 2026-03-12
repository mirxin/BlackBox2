package xin.micro.blackbox.client.hook.proxies.pm;

import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.ProviderInfo;
import android.content.pm.ResolveInfo;
import android.content.pm.ServiceInfo;
import android.os.IInterface;
import android.os.IBinder;
import android.os.Parcel;
import android.os.Process;
import android.os.RemoteException;
import android.util.Log;

import java.lang.reflect.Method;
import java.lang.reflect.InvocationHandler;
import java.lang.reflect.Proxy;
import java.lang.reflect.Field;
import java.lang.reflect.Modifier;
import java.util.HashSet;
import java.util.Set;
import java.util.Arrays;
import java.util.List;
import android.util.SparseArray;

import android.os.Build;
import mirror.android.app.ActivityThread;
import mirror.android.app.ContextImpl;
import mirror.android.content.pm.ParceledListSlice;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.MethodHook;
import xin.micro.blackbox.client.hook.env.ClientSystemEnv;
import xin.micro.blackbox.utils.ComponentUtils;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.client.frameworks.BPackageManager;
import xin.micro.blackbox.utils.Reflector;
import xin.micro.blackbox.utils.compat.BuildCompat;
import xin.micro.blackbox.utils.compat.ParceledListSliceCompat;
import xin.micro.blackbox.client.hook.ClassInvocationStub;
import xin.micro.blackbox.client.hook.IInjectHook;
import android.os.RemoteException;
import java.util.Map;
import java.util.HashMap;
import java.io.FileDescriptor;

import mirror.android.os.ServiceManager;

/**
 * 轻量级PackageManager测试桩
 * 仅原样代理所有方法调用，不实现任何功能
 */
public class LitePackageManagerStub implements IInjectHook {
    private static final String TAG = "LitePackageManagerStub";
    
    private Object mOriginalPm;
    private IBinder mBaseBinder;
    
    public LitePackageManagerStub() {
        mOriginalPm = ActivityThread.sPackageManager.get();
        Object binderObj = ActivityThread.sPackageManager.get();
        if (binderObj instanceof IBinder) {
            mBaseBinder = (IBinder) binderObj;
        } else if (binderObj instanceof IInterface) {
            mBaseBinder = ((IInterface) binderObj).asBinder();
        } else {
            mBaseBinder = null;
        }
    }
    
    private static IBinder getBaseBinder() {
        Object pm = ActivityThread.sPackageManager.get();
        if (pm instanceof IBinder) {
            return (IBinder) pm;
        } else if (pm instanceof IInterface) {
            return ((IInterface) pm).asBinder();
        }
        return null;
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    public void injectHook() {
        try {
            Log.d(TAG, "Starting LitePackageManagerStub inject...");
            


        Object mpmProxyInvocation = Proxy.newProxyInstance(mOriginalPm.getClass().getClassLoader(),
                mOriginalPm.getClass().getInterfaces(), new LiteHandler(mOriginalPm));

            // 创建PackageManager代理
            Object pmProxy = Proxy.newProxyInstance(
                mOriginalPm.getClass().getClassLoader(),
                getAllInterfaces(mOriginalPm.getClass()),
                new PackageManagerHandler(mOriginalPm, mBaseBinder));//放mOriginalPm正常 但是mpmProxyInvocation会报错 错误见下方
                /*
                
03-12 20:01:53.188 27652 27652 F .blackboxa64:p0: java_vm_ext.cc:596] JNI DETECTED ERROR IN APPLICATION: the return type of CallObjectMethodV does not match android.content.pm.ApplicationInfo android.content.pm.IPackageManager.getApplicationInfo(java.lang.String, long, int)
03-12 20:01:53.188 27652 27652 F .blackboxa64:p0: java_vm_ext.cc:596]     in call to CallObjectMethodV
03-12 20:01:53.188 27652 27652 F .blackboxa64:p0: java_vm_ext.cc:596]     from java.lang.String com.example.jnitypedemo.JniBridge.safeGetApplicationInfo(java.lang.String, int, int)
03-12 20:01:53.515 27652 27652 F .blackboxa64:p0: runtime.cc:691] Runtime aborting...
03-12 20:01:53.515 27652 27652 F .blackboxa64:p0: runtime.cc:691] Dumping all threads without mutator lock held
03-12 20:01:53.515 27652 27652 F .blackboxa64:p0: runtime.cc:691] All threads:
03-12 20:01:53.515 27652 27652 F .blackboxa64:p0: runtime.cc:691] DALVIK THREADS (25):
03-12 20:01:53.515 27652 27652 F .blackboxa64:p0: runtime.cc:691] "main" prio=10 tid=1 Runnable
03-12 20:01:53.515 27652 27652 F .blackboxa64:p0: runtime.cc:691]   | group="" sCount=0 ucsCount=0 flags=0 obj=0x72cf7f78 self=0xb40000786ee10800
03-12 20:01:53.515 27652 27652 F .blackboxa64:p0: runtime.cc:691]   | sysTid=27652 nice=-10 cgrp=top-app sched=0/0 handle=0x7916448500
03-12 20:01:53.515 27652 27652 F .blackboxa64:p0: runtime.cc:691]   | state=R schedstat=( 1236321322 56438225 367 ) utm=106 stm=17 core=6 HZ=100
03-12 20:01:53.515 27652 27652 F .blackboxa64:p0: runtime.cc:691]   | stack=0x7ff4de5000-0x7ff4de7000 stackSize=8188KB
03-12 20:01:53.515 27652 27652 F .blackboxa64:p0: runtime.cc:691]   | held mutexes= "abort lock" "mutator lock"(shared held)
                */
            
            // 替换ServiceManager中的服务
            replaceSystemService("package", (IBinder) pmProxy);
            
            Log.d(TAG, "LitePackageManagerStub inject completed");
            
        } catch (Exception e) {
            Log.e(TAG, "Inject failed", e);
        }
    }
    protected void replaceSystemService(String name, IBinder binder) {
        Map<String, IBinder> services = ServiceManager.sCache.get();
        services.put(name, binder);
    }
    
    /**
     * 处理IPackageManager的方法调用
     */
    private static class PackageManagerHandler implements InvocationHandler {
        private Object mBasePm;
        private IBinder mBaseBinder;
        
        PackageManagerHandler(Object basePm, IBinder baseBinder) {
            mBasePm = basePm;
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
                    return proxy;  // 返回代理对象本身作为Binder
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
                    
                    // 可以在这里添加特定方法的拦截逻辑
                    if (code == 3 || "getApplicationInfo".equals(methodCalled)) {
                        Log.d(TAG, "Intercepting getApplicationInfo call");
                        // 在这里添加getApplicationInfo的特殊处理
                    } else if (code == 9 || "checkPermission".equals(methodCalled)) {
                        Log.d(TAG, "Intercepting checkPermission call");
                        // 在这里添加checkPermission的特殊处理
                    }
                    
                    // 调用原始transact
                    return mBaseBinder.transact(code, data, reply, flags);
                }
                
                case "queryLocalInterface": {
                    String descriptor = (String) args[0];
                    Log.d(TAG, "queryLocalInterface: " + descriptor);
                    
                    // 返回远程代理对象，强制走transact通道
                    if ("android.content.pm.IPackageManager".equals(descriptor)) {
                        // 返回同时实现IBinder和IInterface的代理对象
                        return new RemoteBinderProxy(mBaseBinder, mBasePm);
                    }
                    
                    return mBaseBinder.queryLocalInterface(descriptor);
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
            if (sCacheInitialized) return;
            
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
                if (descriptor == null) return;
                
                // 通过Binder对象获取接口的本地代理
                IInterface iInterface = mBaseBinder.queryLocalInterface(descriptor);
                if (iInterface == null) return;
                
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
            if (sMethodNameCache.containsKey(code)) return;
            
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
        
        // 已删除旧的重复实现，使用上面新的动态缓存方案
    }
    
    private static class LiteHandler implements InvocationHandler {
        private Object mBasePm;
        
        LiteHandler(Object basePm) {
            mBasePm = basePm;
        }
        
        @Override
        public Object invoke(Object proxy, Method method, Object[] args) throws Throwable {
            String methodName = method.getName();
                Log.i(TAG, "aaaaxxxxx" + methodName);
            
            try {
                // 调用原始方法
                Object result = method.invoke(mBasePm, args);
                
                // 处理返回值（如果需要）
                return result;
                
            } catch (Throwable e) {
                Log.e(TAG, "Error in method: " + methodName, e);
                throw e.getCause() != null ? e.getCause() : e;
            }
        }
    }
    
    /**
     * 远程Binder代理 - 返回null强制使用transact
     * 注意：这个类同时实现了IInterface，以避免类型转换错误
     */
    private static class RemoteBinderProxy implements IBinder, IInterface {
        private IBinder mBaseBinder;
        private Object mBasePm;
        
        RemoteBinderProxy(IBinder baseBinder, Object basePm) {
            mBaseBinder = baseBinder;
            mBasePm = basePm;
        }
        
        // IInterface 方法
        @Override
        public IBinder asBinder() {
            return this;
        }
        
        // IBinder 方法
        @Override
        public boolean transact(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
            Log.d(TAG, "RemoteBinderProxy.transact: code=" + code);
            
            // 尝试拦截特定的方法调用
            switch (code) {
                case FIRST_CALL_TRANSACTION: // getApplicationInfo 等
                    Log.d(TAG, "Intercepted getApplicationInfo transaction");
                    break;
            }
            
            return mBaseBinder.transact(code, data, reply, flags);
        }
        
        @Override
        public String getInterfaceDescriptor() throws RemoteException {
            return "android.content.pm.IPackageManager";
        }
        
        @Override
        public boolean pingBinder() {
            return mBaseBinder.pingBinder();
        }
        
        @Override
        public boolean isBinderAlive() {
            return mBaseBinder.isBinderAlive();
        }
        
        @Override
        public IInterface queryLocalInterface(String descriptor) {
            Log.d(TAG, "RemoteBinderProxy.queryLocalInterface: " + descriptor);
            // 关键：返回null强制使用transact
            return null;
        }
        
        @Override
        public void dump(FileDescriptor fd, String[] args) throws RemoteException {
            mBaseBinder.dump(fd, args);
        }
        
        @Override
        public void dumpAsync(FileDescriptor fd, String[] args) throws RemoteException {
            mBaseBinder.dumpAsync(fd, args);
        }
        
        @Override
        public void linkToDeath(DeathRecipient recipient, int flags) throws RemoteException {
            mBaseBinder.linkToDeath(recipient, flags);
        }
        
        @Override
        public boolean unlinkToDeath(DeathRecipient recipient, int flags) {
            return mBaseBinder.unlinkToDeath(recipient, flags);
        }
    }
    
    /**
     * 获取类实现的所有接口
     */
    private Class<?>[] getAllInterfaces(Class<?> clazz) {
        Set<Class<?>> interfaces = new HashSet<>();
        collectInterfaces(clazz, interfaces);
        
        // 确保IBinder接口被包含
        interfaces.add(IBinder.class);
        
        return interfaces.toArray(new Class<?>[0]);
    }
    
    /**
     * 递归收集所有接口
     */
    private void collectInterfaces(Class<?> clazz, Set<Class<?>> interfaces) {
        if (clazz == null) return;
        
        // 添加当前类的所有接口
        Class<?>[] ifaces = clazz.getInterfaces();
        if (ifaces.length > 0) {
            interfaces.addAll(Arrays.asList(ifaces));
            
            // 递归收集接口的父接口
            for (Class<?> iface : ifaces) {
                collectInterfaces(iface, interfaces);
            }
        }
        
        // 递归处理父类
        collectInterfaces(clazz.getSuperclass(), interfaces);
    }

}