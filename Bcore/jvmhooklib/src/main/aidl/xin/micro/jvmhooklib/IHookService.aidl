// xin/micro/jvmhooklib/IHookService.aidl
package xin.micro.jvmhooklib;

import xin.micro.jvmhooklib.IHookCallback;

interface IHookService {
    /**
     * Hook 构造函数
     * @param className 类名，如 "android.app.Notification$Action$Builder"
     * @param methodSig 方法签名，如 "(Landroid/graphics/drawable/Icon;Ljava/lang/CharSequence;Landroid/app/PendingIntent;)V"
     * @param callbackId 回调ID，用于标识不同的Hook
     * @return 是否Hook成功
     */
    boolean hookConstructor(String className, String methodSig, int callbackId);
    
    /**
     * Hook 普通方法
     * @param className 类名
     * @param methodName 方法名
     * @param methodSig 方法签名
     * @param callbackId 回调ID
     * @return 是否Hook成功
     */
    boolean hookMethod(String className, String methodName, String methodSig, int callbackId);
    
    /**
     * 取消Hook
     * @param callbackId 回调ID
     * @return 是否成功
     */
    boolean unhook(int callbackId);
    
    /**
     * 获取已Hook的方法列表
     */
    String[] getHookedMethods();
    
    /**
     * 设置Hook回调
     */
    void setCallback(in IHookCallback callback);
    
    /**
     * Hook 字段获取（get）
     * @param className 类名
     * @param fieldName 字段名
     * @param fieldSig 字段签名
     * @param callbackId 回调ID
     * @return 是否Hook成功
     */
    boolean hookFieldGet(String className, String fieldName, String fieldSig, int callbackId);
    
    /**
     * Hook 字段设置（set）
     * @param className 类名
     * @param fieldName 字段名
     * @param fieldSig 字段签名
     * @param callbackId 回调ID
     * @return 是否Hook成功
     */
    boolean hookFieldSet(String className, String fieldName, String fieldSig, int callbackId);
}