package xin.micro.jvmhooklib.examples;

import xin.micro.jvmhooklib.HookManager;
import xin.micro.jvmhooklib.HookCallback;
import android.util.Log;

/**
 * JVM Hook 库使用示例
 * 展示如何 hook 方法、构造函数和字段
 */
public class ExampleHook {
    private static final String TAG = "ExampleHook";
    
    // 目标类示例
    static class TargetClass {
        private String secret = "original";
        public static int staticField = 42;
        
        public TargetClass(String msg) {
            Log.d(TAG, "TargetClass constructor: " + msg);
        }
        
        public String getSecret() {
            return secret;
        }
        
        public void setSecret(String s) {
            secret = s;
        }
        
        public static void staticMethod() {
            Log.d(TAG, "TargetClass.staticMethod called");
        }
    }
    
    public static void runExample() {
        // 初始化 HookManager
        HookManager hookManager = HookManager.get();
        hookManager.initNative();
        
        // 示例1: Hook 构造函数
        HookCallback constructorCallback = new HookCallback() {
            @Override
            public Object[] onBefore(Object thisObj, Object[] args) {
                Log.d(TAG, "构造函数被调用，参数: " + java.util.Arrays.toString(args));
                // 修改参数
                if (args != null && args.length > 0 && args[0] instanceof String) {
                    args[0] = "hooked_" + args[0];
                }
                return args; // 返回修改后的参数
            }
            
            @Override
            public Object onAfter(Object thisObj, Object result) {
                Log.d(TAG, "构造函数执行完毕，对象: " + thisObj);
                return result;
            }
        };
        
        int constructorHookId = hookManager.hookConstructor(TargetClass.class, constructorCallback);
        Log.d(TAG, "Hook 构造函数 ID: " + constructorHookId);
        
        // 示例2: Hook 实例方法
        HookCallback methodCallback = new HookCallback() {
            @Override
            public Object[] onBefore(Object thisObj, Object[] args) {
                Log.d(TAG, "getSecret 方法被调用，this: " + thisObj);
                return null; // 不修改参数
            }
            
            @Override
            public Object onAfter(Object thisObj, Object result) {
                Log.d(TAG, "getSecret 方法返回值: " + result);
                // 修改返回值
                return "hooked_secret";
            }
        };
        
        int methodHookId = hookManager.hookMethod(TargetClass.class, "getSecret", methodCallback);
        Log.d(TAG, "Hook getSecret 方法 ID: " + methodHookId);
        
        // 示例3: Hook 静态方法
        HookCallback staticCallback = new HookCallback() {
            @Override
            public Object[] onBefore(Object thisObj, Object[] args) {
                Log.d(TAG, "staticMethod 被调用，thisObj (应为null): " + thisObj);
                return null;
            }
            
            @Override
            public Object onAfter(Object thisObj, Object result) {
                Log.d(TAG, "staticMethod 执行完毕");
                return result;
            }
        };
        
        int staticHookId = hookManager.hookStaticMethod(TargetClass.class, "staticMethod", staticCallback);
        Log.d(TAG, "Hook 静态方法 ID: " + staticHookId);
        
        // 示例4: Hook 字段获取
        HookCallback fieldGetCallback = new HookCallback() {
            @Override
            public Object[] onBefore(Object thisObj, Object[] args) {
                Log.d(TAG, "字段 secret 被读取，this: " + thisObj);
                return null;
            }
            
            @Override
            public Object onAfter(Object thisObj, Object result) {
                Log.d(TAG, "字段 secret 原值: " + result);
                // 修改返回值
                return "hooked_field_value";
            }
        };
        
        int fieldGetHookId = hookManager.hookFieldGet(TargetClass.class, "secret", fieldGetCallback);
        Log.d(TAG, "Hook 字段获取 ID: " + fieldGetHookId);
        
        // 示例5: Hook 字段设置
        HookCallback fieldSetCallback = new HookCallback() {
            @Override
            public Object[] onBefore(Object thisObj, Object[] args) {
                Log.d(TAG, "字段 secret 被设置，新值: " + java.util.Arrays.toString(args));
                // 可以修改设置的值
                if (args != null && args.length > 0 && args[0] instanceof String) {
                    args[0] = "modified_" + args[0];
                }
                return args;
            }
            
            @Override
            public Object onAfter(Object thisObj, Object result) {
                Log.d(TAG, "字段设置完成");
                return result;
            }
        };
        
        int fieldSetHookId = hookManager.hookFieldSet(TargetClass.class, "secret", fieldSetCallback);
        Log.d(TAG, "Hook 字段设置 ID: " + fieldSetHookId);
        
        // 测试 hook 效果
        testHooks();
        
        // 清理（可选）
        // hookManager.unhook(constructorHookId);
        // hookManager.unhook(methodHookId);
    }
    
    private static void testHooks() {
        Log.d(TAG, "=== 开始测试 Hook 效果 ===");
        
        // 创建对象（会触发构造函数 hook）
        TargetClass obj = new TargetClass("test");
        
        // 调用方法（会触发方法 hook）
        String secret = obj.getSecret();
        Log.d(TAG, "getSecret 返回: " + secret); // 应该输出 "hooked_secret"
        
        // 调用静态方法
        TargetClass.staticMethod();
        
        // 访问字段（会触发字段获取 hook）
        // 注意：由于字段访问是直接内存操作，hook 可能不会生效，取决于实现
        // 这里只是示例
        
        // 设置字段
        obj.setSecret("new_value");
        
        Log.d(TAG, "=== 测试结束 ===");
    }
}