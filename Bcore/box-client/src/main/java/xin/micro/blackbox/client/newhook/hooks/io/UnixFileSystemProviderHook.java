package xin.micro.blackbox.client.newhook.hooks.io;

import android.util.Log;

import java.io.File;
import java.lang.reflect.Method;

import top.canyie.pine.Pine;
import top.canyie.pine.callback.MethodHook;
import xin.micro.blackbox.client.hook.IOManager;

/**
 * 使用 PineCore 框架 hook UnixFileSystemProvider.newDirectoryStream 方法
 * 修复 Termux 安装时的路径重定向问题
 * 
 * 错误堆栈：
 * java.nio.file.NoSuchFileException: /data/data/com.termux/files
 *     at sun.nio.fs.UnixFileSystemProvider.newDirectoryStream(UnixFileSystemProvider.java:447)
 * 
 * @author Micro
 */
public class UnixFileSystemProviderHook {
    private static final String TAG = "UnixFileSystemProviderHook";
    private static final String TARGET_CLASS = "sun.nio.fs.UnixFileSystemProvider";
    private static final String TARGET_METHOD = "newDirectoryStream";
    private static final String TARGET_PATH = "/data/data/com.termux/files";

    public static void register() {
        try {
            Log.i(TAG, "Registering UnixFileSystemProvider hooks...");

            // Hook UnixFileSystemProvider.newDirectoryStream 方法
            hookNewDirectoryStream();

            Log.i(TAG, "UnixFileSystemProvider hooks registered successfully");
        } catch (Throwable e) {
            Log.e(TAG, "Failed to register UnixFileSystemProvider hooks", e);
        }
    }

    /**
     * Hook sun.nio.fs.UnixFileSystemProvider.newDirectoryStream 方法
     */
    private static void hookNewDirectoryStream() {
        try {
            // 获取目标类
            Class<?> targetClass = Class.forName(TARGET_CLASS);
            
            // 获取目标方法参数类型
            Class<?> pathClass = Class.forName("java.nio.file.Path");
            Class<?> filterClass = Class.forName("java.nio.file.DirectoryStream$Filter");
            
            Method targetMethod = targetClass.getDeclaredMethod(TARGET_METHOD, pathClass, filterClass);
            
            // 注册 Hook
            Pine.hook(targetMethod, new NewDirectoryStreamHook());
            
            Log.i(TAG, "Hook installed for " + TARGET_CLASS + "." + TARGET_METHOD);
        } catch (ClassNotFoundException e) {
            Log.e(TAG, "Target class not found: " + TARGET_CLASS, e);
        } catch (NoSuchMethodException e) {
            Log.e(TAG, "Target method not found: " + TARGET_METHOD, e);
        }
    }

    /**
     * newDirectoryStream 方法的 Hook 实现
     */
    public static class NewDirectoryStreamHook extends MethodHook {
        
        @Override
        public void beforeCall(Pine.CallFrame callFrame) throws Throwable {
            try {
                // 参数0: Path dir
                Object pathObj = callFrame.args[0];
                if (pathObj == null) return;
                
                // 获取路径字符串
                String pathStr = pathObj.toString();
                
                // 检查是否是 Termux 的目标路径
                if (pathStr != null && pathStr.contains(TARGET_PATH)) {
                    Log.i(TAG, "Intercepted newDirectoryStream call for path: " + pathStr);
                    
                    // 获取重定向后的路径
                    String redirectedPath = IOManager.get().redirectPath(pathStr);
                    
                    // 确保重定向后的路径存在
                    ensureTermuxDirectories(redirectedPath);
                }
            } catch (Throwable e) {
                Log.e(TAG, "Error in beforeCall", e);
            }
        }

        @Override
        public void afterCall(Pine.CallFrame callFrame) throws Throwable {
            // 不需要后处理，所有准备工作已在 beforeCall 完成
        }
        
        /**
         * 确保 Termux 所需的所有目录都存在
         */
        private void ensureTermuxDirectories(String basePath) {
            // 基础目录
            File baseDir = new File(basePath);
            if (!baseDir.exists()) {
                if (baseDir.mkdirs()) {
                    Log.i(TAG, "Created base directory: " + basePath);
                } else {
                    Log.e(TAG, "Failed to create base directory: " + basePath);
                    return;
                }
            }
            
            // 创建 Termux 标准目录结构
            String[] requiredPaths = {
                "usr",
                "usr/bin",
                "usr/lib",
                "usr/etc",
                "usr/tmp",
                "usr/home",
                "usr/var",
                "usr/opt",
                "usr/include",
                "usr/share"
            };
            
            for (String subPath : requiredPaths) {
                File subDir = new File(baseDir, subPath);
                if (!subDir.exists()) {
                    if (subDir.mkdirs()) {
                        Log.d(TAG, "Created subdirectory: " + subDir.getAbsolutePath());
                    }
                }
            }
        }
    }
}