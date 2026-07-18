package com.example.jnitypedemo;

import android.content.pm.ApplicationInfo;
import android.os.Build;
import android.os.IBinder;
import android.util.Log;

import java.lang.reflect.Method;
import java.util.HashMap;
import java.util.Map;

/**
 * PackageManager助手类，通过反射调用IPackageManager.getApplicationInfo
 * 兼容 Android 5.0 - 14+
 */
public class PackageManagerHelper {
    private static final String TAG = "PackageManagerHelper";
    
    private static final String IPACKAGE_MANAGER_CLASS = "android.content.pm.IPackageManager";
    private static final String SERVICE_MANAGER_CLASS = "android.os.ServiceManager";
    
    private static Object iPackageManager = null;
    private static Method getApplicationInfoMethod = null;
    private static boolean useLongFlags = false;
    private static boolean useUserIdParam = false;
    
    static {
        initIPackageManager();
    }
    
    /**
     * 初始化IPackageManager接口和方法（自动适配版本）
     */
    private static void initIPackageManager() {
        try {
            // 1. 获取 ServiceManager.getService
            Class<?> serviceManagerClass = Class.forName(SERVICE_MANAGER_CLASS);
            Method getServiceMethod = serviceManagerClass.getMethod("getService", String.class);
            IBinder binder = (IBinder) getServiceMethod.invoke(null, "package");
            
            // 2. 获取 IPackageManager.Stub.asInterface
            Class<?> stubClass = Class.forName(IPACKAGE_MANAGER_CLASS + "$Stub");
            Method asInterfaceMethod = stubClass.getMethod("asInterface", IBinder.class);
            iPackageManager = asInterfaceMethod.invoke(null, binder);
            
            if (iPackageManager == null) {
                Log.e(TAG, "IPackageManager为null");
                return;
            }
            
            // 3. 动态查找并选择正确的 getApplicationInfo 方法
            findAndSelectGetApplicationInfoMethod();
            
            Log.i(TAG, String.format("IPackageManager初始化成功, useLongFlags=%s, useUserIdParam=%s", 
                    useLongFlags, useUserIdParam));
        } catch (Exception e) {
            Log.e(TAG, "初始化IPackageManager失败", e);
        }
    }
    
    /**
     * 遍历所有 getApplicationInfo 方法，选择最匹配的签名
     */
    private static void findAndSelectGetApplicationInfoMethod() {
        Method[] methods = iPackageManager.getClass().getMethods();
        Method bestMatch = null;
        int bestScore = -1;
        
        for (Method method : methods) {
            if (!"getApplicationInfo".equals(method.getName())) continue;
            
            Class<?>[] paramTypes = method.getParameterTypes();
            int score = 0;
            boolean hasUserId = false;
            boolean hasLongFlags = false;
            
            // 检查参数类型组合
            if (paramTypes.length >= 2) {
                // 第一个参数必须是 String (packageName)
                if (paramTypes[0] == String.class) {
                    score += 10;
                }
                
                // 第二个参数：int 或 long (flags)
                if (paramTypes[1] == int.class) {
                    score += 5;
                } else if (paramTypes[1] == long.class) {
                    score += 5;
                    hasLongFlags = true;
                }
                
                // 第三个参数：int (userId)
                if (paramTypes.length >= 3 && paramTypes[2] == int.class) {
                    score += 8;
                    hasUserId = true;
                }
            }
            
            // 返回类型必须是 ApplicationInfo
            if (method.getReturnType() == ApplicationInfo.class) {
                score += 20;
            }
            
            // 选择评分最高的方法
            if (score > bestScore) {
                bestScore = score;
                bestMatch = method;
                useLongFlags = hasLongFlags;
                useUserIdParam = hasUserId;
            }
        }
        
        if (bestMatch != null) {
            getApplicationInfoMethod = bestMatch;
            getApplicationInfoMethod.setAccessible(true);
            Log.i(TAG, "选中方法: " + bestMatch);
        } else {
            Log.e(TAG, "未找到合适的 getApplicationInfo 方法");
        }
    }
    
    /**
     * 通过Java反射调用IPackageManager.getApplicationInfo
     * 自动适配不同Android版本的参数签名
     * 
     * @param packageName 包名
     * @param flags 标志位
     * @param userId 用户ID (若方法不支持则忽略)
     * @return ApplicationInfo对象，失败时返回null
     */
    public static ApplicationInfo getApplicationInfo(String packageName, int flags, int userId) {
        if (iPackageManager == null || getApplicationInfoMethod == null) {
            Log.e(TAG, "IPackageManager未初始化");
            return null;
        }
        
        try {
            Object result;
            Class<?>[] paramTypes = getApplicationInfoMethod.getParameterTypes();
            
            // 根据方法签名构造参数
            if (paramTypes.length == 2) {
                // 签名: (String, int) 或 (String, long)
                result = getApplicationInfoMethod.invoke(iPackageManager, 
                        packageName, castFlag(paramTypes[1], flags));
            } else if (paramTypes.length == 3) {
                // 签名: (String, int, int) 或 (String, long, int)
                result = getApplicationInfoMethod.invoke(iPackageManager, 
                        packageName, castFlag(paramTypes[1], flags), userId);
            } else {
                Log.e(TAG, "不支持的方法参数数量: " + paramTypes.length);
                return null;
            }
            
            if (result instanceof ApplicationInfo) {
                return (ApplicationInfo) result;
            } else {
                Log.e(TAG, "返回类型异常: " + (result != null ? result.getClass().getName() : "null"));
                return null;
            }
        } catch (Exception e) {
            Log.e(TAG, "调用异常: " + e.getMessage(), e);
            return null;
        }
    }
    
    /**
     * 将 flags 转换为目标类型
     */
    private static Object castFlag(Class<?> targetType, int flags) {
        if (targetType == long.class || targetType == Long.class) {
            return (long) flags;
        } else {
            return flags;
        }
    }
    
    /**
     * 获取当前用户ID (兼容所有版本)
     */
    public static int getCurrentUserId() {
        try {
            if (Build.VERSION.SDK_INT >= 24) { // Android 7.0+
                Method myUserHandleMethod = android.os.Process.class.getMethod("myUserHandle");
                Object userHandle = myUserHandleMethod.invoke(null);
                Method hashCodeMethod = userHandle.getClass().getMethod("hashCode");
                return (int) hashCodeMethod.invoke(userHandle);
            } else {
                // Android 7.0 以下使用 UserHandle 反射
                try {
                    Class<?> userHandleClass = Class.forName("android.os.UserHandle");
                    Field myUserIdField = userHandleClass.getDeclaredField("myUserId");
                    myUserIdField.setAccessible(true);
                    return myUserIdField.getInt(null);
                } catch (Exception e) {
                    return 0; // 默认用户
                }
            }
        } catch (Exception e) {
            Log.e(TAG, "获取用户ID失败", e);
            return 0;
        }
    }
    
    /**
     * 将ApplicationInfo转换为可读的Map (兼容各版本)
     */
    public static Map<String, Object> applicationInfoToMap(ApplicationInfo appInfo) {
        if (appInfo == null) {
            Map<String, Object> errorMap = new HashMap<>();
            errorMap.put("error", "ApplicationInfo为空");
            return errorMap;
        }
        
        Map<String, Object> map = new HashMap<>();
        
        // 基本字段 (所有版本都有)
        map.put("packageName", appInfo.packageName);
        map.put("sourceDir", appInfo.sourceDir);
        map.put("publicSourceDir", appInfo.publicSourceDir);
        map.put("dataDir", appInfo.dataDir);
        map.put("uid", appInfo.uid);
        map.put("flags", appInfo.flags);
        map.put("enabled", appInfo.enabled);
        map.put("icon", appInfo.icon);
        map.put("labelRes", appInfo.labelRes);
        map.put("className", appInfo.className);
        map.put("processName", appInfo.processName);
        map.put("taskAffinity", appInfo.taskAffinity);
        map.put("targetSdkVersion", appInfo.targetSdkVersion);
        
        // nativeLibraryDir (可能为null)
        try {
            map.put("nativeLibraryDir", appInfo.nativeLibraryDir);
        } catch (NoSuchFieldError e) {
            map.put("nativeLibraryDir", null);
        }
        
        // versionCode: 兼容 long 和 int
        try {
            if (Build.VERSION.SDK_INT >= 28) { // Android 9.0+
                Method method = appInfo.getClass().getMethod("getLongVersionCode");
                map.put("versionCode", method.invoke(appInfo));
            } else {
                map.put("versionCode", appInfo.versionCode);
            }
        } catch (Exception e) {
            map.put("versionCode", -1);
        }
        
        // versionName
        try {
            map.put("versionName", appInfo.versionName);
        } catch (NoSuchFieldError e) {
            try {
                Method method = appInfo.getClass().getMethod("getVersionName");
                map.put("versionName", method.invoke(appInfo));
            } catch (Exception e2) {
                map.put("versionName", null);
            }
        }
        
        return map;
    }
}