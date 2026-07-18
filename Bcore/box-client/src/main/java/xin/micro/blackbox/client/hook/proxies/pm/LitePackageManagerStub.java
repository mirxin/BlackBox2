package xin.micro.blackbox.client.hook.proxies.pm;

import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.os.IBinder;
import android.os.IInterface;
import android.os.Parcel;
import android.os.Parcelable;
import android.os.Process;
import android.util.Log;

import java.lang.reflect.Field;
import java.lang.reflect.InvocationHandler;
import java.lang.reflect.Method;
import java.lang.reflect.Modifier;
import java.lang.reflect.Proxy;
import java.util.HashMap;
import java.util.List;
import java.util.Arrays;

import mirror.android.app.ActivityThread;
import mirror.android.app.ContextImpl;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.utils.Reflector;

// ... 其他 import

public class LitePackageManagerStub extends BinderInvocationStub implements IInterface {
    public static final String TAG = "PackageManagerStub";

    private Object mOriginalPm;
    private IBinder mOriginalBinder;
    
    // ★ 方法名缓存
    private static HashMap<Integer, String> sMethodNameCache = new HashMap<>();
    private static boolean sCacheInitialized = false;

    public LitePackageManagerStub() {
        super(ActivityThread.sPackageManager.get().asBinder());
        mOriginalPm = ActivityThread.sPackageManager.get();
        mOriginalBinder = ActivityThread.sPackageManager.get().asBinder();
    }

    @Override
    public IBinder asBinder() {
        return ActivityThread.sPackageManager.get().asBinder();
    }

    @Override
    protected Object getWho() {
        return ActivityThread.sPackageManager.get();
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        try {
            IBinder originalBinder = ActivityThread.sPackageManager.get().asBinder();
            
            // ★★★ 核心：使用 BinderHookHandler 风格的处理 ★★★
            IBinder binderProxy = (IBinder) Proxy.newProxyInstance(
                originalBinder.getClass().getClassLoader(),
                new Class[]{IBinder.class},
                new SmartBinderHandler(originalBinder, proxyInvocation)
            );
            
            replaceSystemService("package", binderProxy);
            ActivityThread.sPackageManager.set((IInterface) proxyInvocation);
            
            // 替换 ContextImpl 中的 PackageManager
            Object systemContext = ActivityThread.getSystemContext.call(BClient.mainThread());
            PackageManager packageManager = ContextImpl.mPackageManager.get(systemContext);
            if (packageManager != null) {
                Reflector.on("android.app.ApplicationPackageManager")
                    .field("mPM")
                    .set(packageManager, proxyInvocation);
            }
            
            Log.i(TAG, "★★★★★ Smart Binder Handler installed! ★★★★★");
        } catch (Exception e) {
            Log.e(TAG, "Failed to inject PackageManager hook", e);
            e.printStackTrace();
        }
    }

    // ★★★ 智能 Binder 处理器 ★★★
    private class SmartBinderHandler implements InvocationHandler {
        private final IBinder mTarget;
        private final Object mProxyInvocation; // IPackageManager 代理
        
        SmartBinderHandler(IBinder target, Object proxyInvocation) {
            this.mTarget = target;
            this.mProxyInvocation = proxyInvocation;
        }
        
        @Override
        public Object invoke(Object proxy, Method method, Object[] args) throws Throwable {
            String methodName = method.getName();
            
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
                if (shouldHookMethod(methodCalled)) {
                    Log.i(TAG, "★★★★★ Smart hook: " + methodCalled);
                    
                    // ★★★ 核心技巧：通过反射调用 IPackageManager 的方法 ★★★
                    // 1. 创建一个新的 Parcel 来解析参数（但不直接操作原始 Parcel）
                    // 2. 通过 mProxyInvocation 调用对应方法
                    // 3. 将结果写入 reply
                    
                    Object result = invokeMethodOnProxy(methodCalled, data);
                    if (result != null) {
                        // 写入成功结果
                        reply.writeNoException();
                        writeResultToParcel(reply, result);
                        return true;
                    }
                }
                
                // 不需要 Hook 的方法，转发给原始 Binder
                return method.invoke(mTarget, args);
            }
            
            // ★ queryLocalInterface：返回 null，强制走远程
            if ("queryLocalInterface".equals(methodName)) {
                return null;
            }
            
            return method.invoke(mTarget, args);
        }
        
        // ★★★ 通过反射调用 Proxy 的方法 ★★★
        private Object invokeMethodOnProxy(String methodName, Parcel data) throws Exception {
            try {
                // 1. 获取方法
                Method[] methods = mProxyInvocation.getClass().getMethods();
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
                Log.i("Microx","xxx "+Arrays.toString(args));
                
                // 3. ★★★ 调用方法前可以进行自定义处理 ★★★
                // 例如：修改包名
                if ("getApplicationInfo".equals(methodName) && args.length >= 1) {
                    String originalPkg = (String) args[0];
                    Log.i(TAG, "getApplicationInfo called for: " + originalPkg);
                    
                    // ★ 自定义：对特定包返回伪造数据
                    if ("com.example.target".equals(originalPkg)) {
                        return createFakeApplicationInfo(originalPkg);
                    }
                    
                    // ★ 自定义：包名重定向
                    // if (shouldRedirect(originalPkg)) {
                    //     args[0] = getRedirectTarget(originalPkg);
                    // }
                }
                
                // 4. ★★★ 调用远程方法 ★★★
                return targetMethod.invoke(mProxyInvocation, args);
                
            } catch (Exception e) {
                Log.e(TAG, "Error invoking method: " + methodName, e);
                return null;
            }
        }
        
        // ★★★ 从 Parcel 解析参数 ★★★
        private Object[] parseParamsFromParcel(String methodName, Class<?>[] paramTypes, Parcel data) {
            try {
                // ★ 保存当前位置
                int savedPos = data.dataPosition();
                
                // ★ 读取接口描述符（跳过）
                data.readString();
                
                // ★ 根据方法名解析参数
                Object[] args = new Object[paramTypes.length];
                for (int i = 0; i < paramTypes.length; i++) {
                    Class<?> type = paramTypes[i];
                    args[i] = readValueFromParcel(data, type);
                }
                
                // ★ 恢复位置（很重要！因为调用方可能还需要使用 data）
                // 但是我们已经读取了参数，后续不再使用 data
                // 所以不需要恢复
                
                return args;
                
            } catch (Exception e) {
                Log.e(TAG, "Error parsing params for: " + methodName, e);
                return null;
            }
        }
        
        // ★ 从 Parcel 读取值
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
                Method creator = (Method)type.getField("CREATOR").get(null);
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
    }

    // ★★★ 工具方法 ★★★
    
    private static ApplicationInfo createFakeApplicationInfo(String packageName) {
        ApplicationInfo info = new ApplicationInfo();
        info.packageName = packageName;
        info.sourceDir = "/data/app/fake-" + packageName;
        info.publicSourceDir = "/data/app/fake-" + packageName;
        info.dataDir = "/data/data/fake-" + packageName;
        info.uid = Process.myUid();
        info.flags = ApplicationInfo.FLAG_DEBUGGABLE;
        return info;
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
        if (!sCacheInitialized) {
            initMethodNameCache();
        }
        String name = sMethodNameCache.get(code);
        return name != null ? name : "unknown_" + code;
    }
    
    private synchronized void initMethodNameCache() {
        if (sCacheInitialized) return;
        try {
            Class<?> stubClass = Class.forName("android.content.pm.IPackageManager$Stub");
            for (Field field : stubClass.getDeclaredFields()) {
                if (field.getName().startsWith("TRANSACTION_") && field.getType() == int.class) {
                    field.setAccessible(true);
                    int code = field.getInt(null);
                    String name = field.getName().substring("TRANSACTION_".length());
                    name = Character.toLowerCase(name.charAt(0)) + name.substring(1);
                    sMethodNameCache.put(code, name);
                }
            }
            sCacheInitialized = true;
            Log.d(TAG, "Cached " + sMethodNameCache.size() + " methods");
        } catch (Exception e) {
            Log.e(TAG, "Failed to init cache", e);
            sCacheInitialized = true;
        }
    }
    
    private boolean shouldHookMethod(String methodName) {
        if (methodName == null) return false;
        return methodName.equals("getApplicationInfo") ||
               methodName.equals("getPackageInfo") ||
               methodName.equals("resolveActivity");
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }
}