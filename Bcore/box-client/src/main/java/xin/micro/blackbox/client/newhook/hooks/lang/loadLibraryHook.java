package xin.micro.blackbox.client.newhook.hooks.lang;

import android.util.Log;

import java.lang.reflect.Method;

import top.canyie.pine.Pine;
import top.canyie.pine.callback.MethodHook;
import xin.micro.blackbox.client.hook.IOManager;

/**
 * 使用 PineCore 框架 hook 库加载方法
 * 监控和记录 Native 库的加载过程
 * 
 * @author Micro
 */
public class loadLibraryHook {
    private static final String TAG = "loadLibraryHook";
    
    // 需要监控的库名模式
    private static final String[] MONITOR_PATTERNS = {
        "*",  // 监控所有库
    };
    
    // 需要阻止加载的库名模式
    private static final String[] BLOCK_PATTERNS = {
        // 默认不阻止任何库
    };

    public static void register() {
        try {
            Log.i(TAG, "Registering loadLibrary hooks...");

            // Hook Runtime.loadLibrary 方法
            hookLoadLibrary();

            // Hook Runtime.load 方法
            hookLoad();

            // Hook 底层的 nativeLoad 方法
            hookNativeLoad();

            Log.i(TAG, "loadLibrary hooks registered successfully");
        } catch (Throwable e) {
            Log.e(TAG, "Failed to register loadLibrary hooks", e);
        }
    }

    /**
     * Hook java.lang.Runtime.loadLibrary(String libname)
     */
    private static void hookLoadLibrary() {
        try {
            Class<?> targetClass = Class.forName("java.lang.Runtime");
            Method targetMethod = targetClass.getDeclaredMethod("loadLibrary", String.class);
            
            Pine.hook(targetMethod, new LoadLibraryHook());
            
            Log.i(TAG, "Hook installed for Runtime.loadLibrary");
        } catch (ClassNotFoundException | NoSuchMethodException e) {
            Log.e(TAG, "Failed to hook Runtime.loadLibrary", e);
        }
    }

    /**
     * Hook java.lang.Runtime.load(String libname)
     */
    private static void hookLoad() {
        try {
            Class<?> targetClass = Class.forName("java.lang.Runtime");
            Method targetMethod = targetClass.getDeclaredMethod("load", String.class);
            
            Pine.hook(targetMethod, new LoadHook());
            
            Log.i(TAG, "Hook installed for Runtime.load");
        } catch (ClassNotFoundException | NoSuchMethodException e) {
            Log.e(TAG, "Failed to hook Runtime.load", e);
        }
    }

    /**
     * Hook 底层的 nativeLoad 方法 (实际加载库的方法)
     */
    private static void hookNativeLoad() {
        try {
            // 尝试不同的可能类名
            Class<?>[] possibleClasses = {
                Class.forName("java.lang.Runtime"),
                Class.forName("dalvik.system.NativeStart"),
                Class.forName("java.lang.Daemons")
            };
            
            Class<?> targetClass = null;
            Method targetMethod = null;
            
            for (Class<?> clazz : possibleClasses) {
                try {
                    // 尝试不同的方法签名
                    Method[] methods = clazz.getDeclaredMethods();
                    for (Method method : methods) {
                        if (method.getName().contains("nativeLoad") || 
                            method.getName().contains("loadNative")) {
                            targetMethod = method;
                            targetClass = clazz;
                            break;
                        }
                    }
                } catch (Throwable ignored) {}
            }
            
            if (targetMethod != null) {
                Pine.hook(targetMethod, new NativeLoadHook());
                Log.i(TAG, "Hook installed for nativeLoad in " + targetClass.getName());
            } else {
                Log.w(TAG, "Could not find nativeLoad method");
            }
        } catch (Throwable e) {
            Log.e(TAG, "Failed to hook nativeLoad", e);
        }
    }

    /**
     * 检查是否需要监控特定库
     */
    private static boolean shouldMonitor(String libName) {
        if (libName == null || libName.isEmpty()) {
            return false;
        }
        
        for (String pattern : MONITOR_PATTERNS) {
            if (pattern.equals("*") || pattern.equals(libName)) {
                return true;
            }
            if (pattern.endsWith("*") && libName.startsWith(pattern.substring(0, pattern.length() - 1))) {
                return true;
            }
        }
        return false;
    }

    /**
     * 检查是否需要阻止特定库的加载
     */
    private static boolean shouldBlock(String libName) {
        if (libName == null || libName.isEmpty()) {
            return false;
        }
        
        for (String pattern : BLOCK_PATTERNS) {
            if (pattern.equals(libName)) {
                return true;
            }
            if (pattern.endsWith("*") && libName.startsWith(pattern.substring(0, pattern.length() - 1))) {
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
            StackTraceElement caller = stackTrace[4]; // 跳过当前方法、hook方法、目标方法
            return caller.getClassName() + "." + caller.getMethodName() + ":" + caller.getLineNumber();
        }
        return "unknown";
    }

    /**
     * Runtime.loadLibrary 方法的 Hook
     */
    public static class LoadLibraryHook extends MethodHook {
        
        @Override
        public void beforeCall(Pine.CallFrame callFrame) throws Throwable {
            try {
                String libName = (String) callFrame.args[0];
                String caller = getCallerInfo();
                
                Log.i(TAG, "Before loadLibrary: " + libName + " (called by: " + caller + ")");
                
                // 检查是否需要阻止加载
                if (shouldBlock(libName)) {
                    Log.w(TAG, "Blocking library loading: " + libName);
                    callFrame.setResult(null); // 阻止加载
                }
            } catch (Throwable e) {
                Log.e(TAG, "Error in LoadLibraryHook.beforeCall", e);
            }
        }

        @Override
        public void afterCall(Pine.CallFrame callFrame) throws Throwable {
            try {
                String libName = (String) callFrame.args[0];
                
                if (callFrame.getThrowable() != null) {
                    Log.e(TAG, "loadLibrary failed: " + libName, callFrame.getThrowable());
                } else {
                    Log.i(TAG, "loadLibrary completed: " + libName);
                }
            } catch (Throwable e) {
                Log.e(TAG, "Error in LoadLibraryHook.afterCall", e);
            }
        }
    }

    /**
     * Runtime.load 方法的 Hook
     */
    public static class LoadHook extends MethodHook {
        
        @Override
        public void beforeCall(Pine.CallFrame callFrame) throws Throwable {
            try {
                String libName = (String) callFrame.args[0];
                String caller = getCallerInfo();
                
                Log.i(TAG, "Before load: " + libName + " (called by: " + caller + ")");
                
                if (shouldBlock(libName)) {
                    Log.w(TAG, "Blocking library loading: " + libName);
                    callFrame.setResult(null);
                }
            } catch (Throwable e) {
                Log.e(TAG, "Error in LoadHook.beforeCall", e);
            }
        }

        @Override
        public void afterCall(Pine.CallFrame callFrame) throws Throwable {
            try {
                String libName = (String) callFrame.args[0];
                
                if (callFrame.getThrowable() != null) {
                    Log.e(TAG, "load failed: " + libName, callFrame.getThrowable());
                } else {
                    Log.i(TAG, "load completed: " + libName);
                }
            } catch (Throwable e) {
                Log.e(TAG, "Error in LoadHook.afterCall", e);
            }
        }
    }

    /**
     * nativeLoad 方法的 Hook
     */
    public static class NativeLoadHook extends MethodHook {
        
        @Override
        public void beforeCall(Pine.CallFrame callFrame) throws Throwable {
            try {
                // 参数通常是 filename, classLoader 等
                // 不同 Android 版本参数不同，需要根据实际情况调整
                if (callFrame.args.length > 0) {
                    String libName = String.valueOf(callFrame.args[0]);
                    String caller = getCallerInfo();
                    
                    Log.d(TAG, "Native library loading: " + libName + " (via: " + caller + ")");
                }
            } catch (Throwable e) {
                Log.e(TAG, "Error in NativeLoadHook.beforeCall", e);
            }
        }
    }
}