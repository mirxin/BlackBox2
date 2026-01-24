// xin/micro/jvmhooklib/HookManager.java
package xin.micro.jvmhooklib;

import android.os.IBinder;
import android.os.RemoteException;
import android.util.Log;
import android.os.Process;

import java.lang.reflect.Constructor;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.lang.reflect.Modifier;
import java.util.HashMap;
import java.util.Map;

public class HookManager {
    private static final String TAG = "JVMHookLib";

    private static HookManager sInstance;
    private IHookService mHookService;
    private Map<Integer, HookCallback> mCallbacks = new HashMap<>();
    private int mCallbackIdCounter = 1000;

    public static HookManager get() {
        if (sInstance == null) {
            sInstance = new HookManager();
        }
        return sInstance;
    }

    // 初始化Native服务
    public native boolean initNative();

    // 获取Hook服务
    private native IHookService getHookServiceNative();

    public IHookService getHookService() {
        if (mHookService == null) {
            mHookService = getHookServiceNative();
        }
        return mHookService;
    }

    /**
     * Hook 构造函数（简化版）
     */
    public <T> int hookConstructor(Class<T> clazz, HookCallback callback) {
        try {
            // 获取所有构造函数
            Constructor<?>[] constructors = clazz.getDeclaredConstructors();

            int callbackId = mCallbackIdCounter++;
            mCallbacks.put(callbackId, callback);

            IHookService service = getHookService();
            if (service != null) {
                for (Constructor<?> constructor : constructors) {
                    String sig = getMethodSignature(constructor);
                    boolean success = service.hookConstructor(clazz.getName(), sig, callbackId);
                    if (success) {
                        Log.d(TAG, "Hook构造函数成功: " + clazz.getName() + sig);
                    }
                }
                return callbackId;
            }
        } catch (Exception e) {
            Log.e(TAG, "Hook构造函数失败", e);
        }
        return -1;
    }

    /**
     * Hook Notification.Action.Builder 的特定构造函数
     */
    public int hookNotificationBuilder(HookCallback callback) {
        int callbackId = mCallbackIdCounter++;
        mCallbacks.put(callbackId, callback);

        try {
            IHookService service = getHookService();
            if (service != null) {
                // Hook (Icon, CharSequence, PendingIntent) 构造函数
                service.hookConstructor(
                        "android.app.Notification$Action$Builder",
                        "(Landroid/graphics/drawable/Icon;Ljava/lang/CharSequence;Landroid/app/PendingIntent;)V",
                        callbackId);

                // Hook (int, CharSequence, PendingIntent) 构造函数
                service.hookConstructor(
                        "android.app.Notification$Action$Builder",
                        "(ILjava/lang/CharSequence;Landroid/app/PendingIntent;)V",
                        callbackId);

                // Hook (Action) 构造函数
                service.hookConstructor(
                        "android.app.Notification$Action$Builder",
                        "(Landroid/app/Notification$Action;)V",
                        callbackId);

                return callbackId;
            }
        } catch (RemoteException e) {
            Log.e(TAG, "Hook Notification.Builder 失败", e);
        }
        return -1;
    }

    /**
     * Hook 普通方法（包括静态方法）
     */
    public int hookMethod(Class<?> clazz, String methodName, HookCallback callback) {
        int callbackId = mCallbackIdCounter++;
        mCallbacks.put(callbackId, callback);

        try {
            // 找到所有同名方法（包括静态和非静态）
            Method[] methods = clazz.getDeclaredMethods();
            IHookService service = getHookService();

            if (service != null) {
                for (Method method : methods) {
                    if (method.getName().equals(methodName)) {
                        String sig = getMethodSignature(method);
                        service.hookMethod(clazz.getName(), methodName, sig, callbackId);
                        Log.d(TAG, "Hook方法: " + clazz.getName() + "." + methodName + sig);
                    }
                }
                return callbackId;
            }
        } catch (Exception e) {
            Log.e(TAG, "Hook方法失败", e);
        }
        return -1;
    }

    /**
     * Hook 静态方法（仅静态）
     */
    public int hookStaticMethod(Class<?> clazz, String methodName, HookCallback callback) {
        int callbackId = mCallbackIdCounter++;
        mCallbacks.put(callbackId, callback);

        try {
            // 找到所有静态方法
            Method[] methods = clazz.getDeclaredMethods();
            IHookService service = getHookService();

            if (service != null) {
                for (Method method : methods) {
                    if (method.getName().equals(methodName) && Modifier.isStatic(method.getModifiers())) {
                        String sig = getMethodSignature(method);
                        service.hookMethod(clazz.getName(), methodName, sig, callbackId);
                        Log.d(TAG, "Hook静态方法: " + clazz.getName() + "." + methodName + sig);
                    }
                }
                return callbackId;
            }
        } catch (Exception e) {
            Log.e(TAG, "Hook静态方法失败", e);
        }
        return -1;
    }

    /**
     * Hook 特定签名的方法（精确匹配）
     */
    public int hookMethodWithSignature(Class<?> clazz, String methodName, String methodSig, HookCallback callback) {
        int callbackId = mCallbackIdCounter++;
        mCallbacks.put(callbackId, callback);

        try {
            IHookService service = getHookService();
            if (service != null) {
                boolean success = service.hookMethod(clazz.getName(), methodName, methodSig, callbackId);
                if (success) {
                    Log.d(TAG, "Hook方法（精确签名）: " + clazz.getName() + "." + methodName + methodSig);
                    return callbackId;
                }
            }
        } catch (Exception e) {
            Log.e(TAG, "Hook方法（精确签名）失败", e);
        }
        return -1;
    }

    /**
     * Hook Notification.Action.Builder.build() 方法
     */
    public int hookBuilderBuildMethod(HookCallback callback) {
        int callbackId = mCallbackIdCounter++;
        mCallbacks.put(callbackId, callback);

        try {
            IHookService service = getHookService();
            if (service != null) {
                service.hookMethod(
                        "android.app.Notification$Action$Builder",
                        "build",
                        "()Landroid/app/Notification$Action;",
                        callbackId);
                return callbackId;
            }
        } catch (RemoteException e) {
            Log.e(TAG, "Hook build() 方法失败", e);
        }
        return -1;
    }

    // 获取回调
    public HookCallback getCallback(int callbackId) {
        return mCallbacks.get(callbackId);
    }

    // 取消Hook
    public boolean unhook(int callbackId) {
        try {
            IHookService service = getHookService();
            if (service != null) {
                boolean success = service.unhook(callbackId);
                if (success) {
                    mCallbacks.remove(callbackId);
                }
                return success;
            }
        } catch (RemoteException e) {
            Log.e(TAG, "取消Hook失败", e);
        }
        return false;
    }

    // 获取方法签名
    private String getMethodSignature(Method method) {
        return getMethodSignature(method.getParameterTypes(), method.getReturnType());
    }

    private String getMethodSignature(Constructor<?> constructor) {
        return getMethodSignature(constructor.getParameterTypes(), void.class);
    }

    private String getMethodSignature(Class<?>[] params, Class<?> returnType) {
        StringBuilder sb = new StringBuilder("(");
        for (Class<?> param : params) {
            sb.append(getTypeSignature(param));
        }
        sb.append(")");
        sb.append(getTypeSignature(returnType));
        return sb.toString();
    }

    private String getTypeSignature(Class<?> type) {
        if (type == void.class)
            return "V";
        if (type == boolean.class)
            return "Z";
        if (type == byte.class)
            return "B";
        if (type == char.class)
            return "C";
        if (type == short.class)
            return "S";
        if (type == int.class)
            return "I";
        if (type == long.class)
            return "J";
        if (type == float.class)
            return "F";
        if (type == double.class)
            return "D";

        if (type.isArray()) {
            return "[" + getTypeSignature(type.getComponentType());
        }

        return "L" + type.getName().replace('.', '/') + ";";
    }

    /**
     * Hook 字段获取（get）
     */
    public int hookFieldGet(Class<?> clazz, String fieldName, HookCallback callback) {
        int callbackId = mCallbackIdCounter++;
        mCallbacks.put(callbackId, callback);

        try {
            Field field = clazz.getDeclaredField(fieldName);
            String fieldSig = getTypeSignature(field.getType());
            IHookService service = getHookService();
            if (service != null) {
                boolean success = service.hookFieldGet(clazz.getName(), fieldName, fieldSig, callbackId);
                if (success) {
                    Log.d(TAG, "Hook字段获取: " + clazz.getName() + "." + fieldName + " " + fieldSig);
                    return callbackId;
                }
            }
        } catch (Exception e) {
            Log.e(TAG, "Hook字段获取失败", e);
        }
        return -1;
    }

    /**
     * Hook 字段设置（set）
     */
    public int hookFieldSet(Class<?> clazz, String fieldName, HookCallback callback) {
        int callbackId = mCallbackIdCounter++;
        mCallbacks.put(callbackId, callback);

        try {
            Field field = clazz.getDeclaredField(fieldName);
            String fieldSig = getTypeSignature(field.getType());
            IHookService service = getHookService();
            if (service != null) {
                boolean success = service.hookFieldSet(clazz.getName(), fieldName, fieldSig, callbackId);
                if (success) {
                    Log.d(TAG, "Hook字段设置: " + clazz.getName() + "." + fieldName + " " + fieldSig);
                    return callbackId;
                }
            }
        } catch (Exception e) {
            Log.e(TAG, "Hook字段设置失败", e);
        }
        return -1;
    }

    // 加载Native库
    static {
        if (Process.is64Bit()) {
            System.loadLibrary("jvmhook64");
        } else {
            System.loadLibrary("jvmhook");
        }
    }
}