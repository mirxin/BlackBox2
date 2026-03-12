package xin.micro.blackbox.client.newhook.hooks.pm;

import android.content.pm.ApplicationInfo;
import android.util.Log;

import java.lang.reflect.Method;

import top.canyie.pine.Pine;
import top.canyie.pine.callback.MethodHook;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.env.ClientSystemEnv;
import xin.micro.blackbox.client.frameworks.BPackageManager;

/**
 * 使用 PineCore 框架 hook IPackageManager 相关方法
 * 监控和拦截应用信息查询
 * 
 * @author Micro
 */
public class PackageManagerHook {
    private static final String TAG = "PackageManagerHook";
    
    // 目标接口和类
    private static final String TARGET_INTERFACE = "android.content.pm.IPackageManager";
    
    // 需要监控的包名模式
    private static final String[] MONITOR_PACKAGES = {
        "*",  // 监控所有包
    };
    
    // 需要重定向的包名
    private static final String[] REDIRECT_PACKAGES = {
        // 可以配置需要重定向的包
    };

    public static void register() {
        try {
            Log.i(TAG, "Registering PackageManager hooks...");

            // Hook getApplicationInfo 方法（两种签名）
            hookGetApplicationInfo();

            Log.i(TAG, "PackageManager hooks registered successfully");
        } catch (Throwable e) {
            Log.e(TAG, "Failed to register PackageManager hooks", e);
        }
    }

    /**
     * 获取 IPackageManager 接口的 Binder 代理对象
     */
    private static Object getIPackageManager() {
        try {
            // 通过 ServiceManager 获取 IPackageManager
            Class<?> serviceManagerClass = Class.forName("android.os.ServiceManager");
            Method getServiceMethod = serviceManagerClass.getDeclaredMethod("getService", String.class);
            Object binder = getServiceMethod.invoke(null, "package");
            
            // 转换为 IPackageManager 接口
            Class<?> stubClass = Class.forName(TARGET_INTERFACE + "$Stub");
            Method asInterfaceMethod = stubClass.getDeclaredMethod("asInterface", android.os.IBinder.class);
            return asInterfaceMethod.invoke(null, binder);
        } catch (Exception e) {
            Log.e(TAG, "Failed to get IPackageManager", e);
            return null;
        }
    }

    /**
     * Hook getApplicationInfo 方法的两种签名：
     * 1. getApplicationInfo(String packageName, long flags, int userId)
     * 2. getApplicationInfo(String packageName, int flags, int userId)
     */
    private static void hookGetApplicationInfo() {
        try {
            // 直接通过 ServiceManager 获取 IPackageManager 的 Stub.asInterface 方式
            // 但为了确保 Hook 的是原始方法，我们使用 Class.forName 找到接口并 Hook 所有实现
            Class<?> iPmClass;
            try {
                iPmClass = Class.forName(TARGET_INTERFACE);
            } catch (ClassNotFoundException e) {
                Log.e(TAG, "Cannot find IPackageManager class", e);
                return;
            }
            
            // 查找所有 getApplicationInfo 方法（在接口中定义）
            Method[] methods = iPmClass.getDeclaredMethods();
            for (Method method : methods) {
                if (method.getName().equals("getApplicationInfo")) {
                    Class<?>[] paramTypes = method.getParameterTypes();
                    
                    // 检查参数类型：第一个参数是 String，最后一个参数是 int (userId)
                    // 兼容所有参数组合
                    if (paramTypes.length >= 2 &&
                        paramTypes[0] == String.class &&
                        paramTypes[paramTypes.length - 1] == int.class) {
                        
                        Log.i(TAG, "Found getApplicationInfo method with params: " + getParamTypesString(paramTypes));
                        // 使用 Pine.hook 但确保我们不修改方法签名
                        Pine.hook(method, new GetApplicationInfoHook());
                    }
                }
            }
            
            Log.i(TAG, "Hook installed for IPackageManager.getApplicationInfo");
        } catch (Throwable e) {
            Log.e(TAG, "Failed to hook getApplicationInfo", e);
        }
    }

    /**
     * 获取参数类型字符串（用于日志）
     */
    private static String getParamTypesString(Class<?>[] paramTypes) {
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < paramTypes.length; i++) {
            if (i > 0) sb.append(", ");
            sb.append(paramTypes[i].getSimpleName());
        }
        return sb.toString();
    }

    /**
     * 检查是否需要监控特定包
     */
    private static boolean shouldMonitor(String packageName) {
        if (packageName == null || packageName.isEmpty()) {
            return false;
        }
        
        for (String pattern : MONITOR_PACKAGES) {
            if (pattern.equals("*") || pattern.equals(packageName)) {
                return true;
            }
            if (pattern.endsWith("*") && packageName.startsWith(pattern.substring(0, pattern.length() - 1))) {
                return true;
            }
        }
        return false;
    }

    /**
     * 检查是否需要重定向包名
     */
    private static boolean shouldRedirect(String packageName) {
        if (packageName == null || packageName.isEmpty()) {
            return false;
        }
        
        for (String pattern : REDIRECT_PACKAGES) {
            if (pattern.equals(packageName) || 
                (pattern.endsWith("*") && packageName.startsWith(pattern.substring(0, pattern.length() - 1)))) {
                return true;
            }
        }
        return false;
    }

    /**
     * 获取调用者信息（用于调试）
     */
    private static String getCallerInfo() {
        StackTraceElement[] stackTrace = Thread.currentThread().getStackTrace();
        if (stackTrace.length >= 5) {
            StackTraceElement caller = stackTrace[4];
            return caller.getClassName() + "." + caller.getMethodName() + ":" + caller.getLineNumber();
        }
        return "unknown";
    }

    /**
     * 安全地获取 flags 值（兼容 long 和 int）- 仅用于日志，不修改
     */
    private static long getFlagsValue(Object flagsObj) {
        if (flagsObj instanceof Long) {
            return (Long) flagsObj;
        } else if (flagsObj instanceof Integer) {
            return ((Integer) flagsObj).longValue();
        } else if (flagsObj != null) {
            // 记录意外类型
            Log.d(TAG, "Unexpected flags type: " + flagsObj.getClass().getName());
        }
        return 0L;
    }

    /**
     * getApplicationInfo 方法的 Hook 实现
     */
    public static class GetApplicationInfoHook extends MethodHook {
        
        @Override
        public void beforeCall(Pine.CallFrame callFrame) throws Throwable {
            // 仅用于监控，不修改任何参数，确保 JNI 层看到的方法签名完全一致
            try {
                if (callFrame.args.length >= 1 && callFrame.args[0] instanceof String) {
                    String packageName = (String) callFrame.args[0];
                    
                    // 提取 flags 和 userId 用于日志，但不修改它们
                    long flags = 0;
                    int userId = 0;
                    
                    if (callFrame.args.length >= 2) {
                        flags = getFlagsValue(callFrame.args[1]);
                    }
                    
                    if (callFrame.args.length >= 3) {
                        Object lastArg = callFrame.args[callFrame.args.length - 1];
                        if (lastArg instanceof Integer) {
                            userId = (Integer) lastArg;
                        }
                    }
                    
                    String caller = getCallerInfo();
                    
                    // 仅记录 MT 管理器的调用以便调试
                    if (packageName != null && packageName.contains("mt")) {
                        Log.i(TAG, "MT Manager calling getApplicationInfo: " + packageName +
                              " (flags: 0x" + Long.toHexString(flags) +
                              ", userId: " + userId +
                              ", called by: " + caller + ")");
                    }
                    
                    // 重要：绝对不修改任何参数，保持原始调用
                    // 不执行任何重定向，不修改 packageName
                    // 确保 JNI 层看到的方法调用与原始完全一致
                }
            } catch (Throwable e) {
                // 捕获异常但不抛出，避免影响原始调用
                Log.e(TAG, "Error in GetApplicationInfoHook.beforeCall (ignored)", e);
            }
        }

        @Override
        public void afterCall(Pine.CallFrame callFrame) throws Throwable {
            // 仅用于监控，不修改返回值
            try {
                if (callFrame.args.length >= 1 && callFrame.args[0] instanceof String) {
                    String packageName = (String) callFrame.args[0];
                    
                    if (packageName != null && packageName.contains("mt")) {
                        if (callFrame.getThrowable() != null) {
                            Log.e(TAG, "MT Manager getApplicationInfo failed for " + packageName,
                                  callFrame.getThrowable());
                        } else {
                            Object result = callFrame.getResult();
                            if (result instanceof ApplicationInfo) {
                                ApplicationInfo appInfo = (ApplicationInfo) result;
                                Log.i(TAG, "MT Manager getApplicationInfo succeeded: " +
                                      appInfo.packageName + " (uid: " + appInfo.uid + ")");
                            } else {
                                Log.w(TAG, "MT Manager getApplicationInfo returned non-ApplicationInfo: " +
                                      (result != null ? result.getClass().getName() : "null"));
                            }
                        }
                    }
                }
                
                // 重要：不修改返回值，不调用 modifyApplicationInfo
                // 确保 JNI 层获取到的返回值类型与原始完全一致
            } catch (Throwable e) {
                // 捕获异常但不抛出，避免影响原始调用
                Log.e(TAG, "Error in GetApplicationInfoHook.afterCall (ignored)", e);
            }
        }
        
        /**
         * 修改 ApplicationInfo 的示例方法
         */
        private void modifyApplicationInfo(ApplicationInfo appInfo) {
            try {
                // 示例：修改应用名称（需要配合资源 Hook）
                // appInfo.name = "Modified App Name";
                
                // 示例：修改 UID（需要权限）
                // appInfo.uid = 10000;
                
                Log.d(TAG, "Modified ApplicationInfo for " + appInfo.packageName);
            } catch (Throwable e) {
                Log.e(TAG, "Failed to modify ApplicationInfo", e);
            }
        }
    }
}