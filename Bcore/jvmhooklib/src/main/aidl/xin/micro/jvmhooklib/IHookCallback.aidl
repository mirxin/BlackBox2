// xin/micro/jvmhooklib/IHookCallback.aidl
package xin.micro.jvmhooklib;

import xin.micro.jvmhooklib.ParcelableObject;

interface IHookCallback {
    /**
     * Hook前回调
     * @param callbackId Hook的ID
     * @param thisObj 调用对象（静态方法为null）
     * @param args 参数数组
     * @return 修改后的参数（null表示不修改）
     */
    ParcelableObject[] onBeforeHook(int callbackId, in ParcelableObject thisObj, in ParcelableObject[] args);
    
    /**
     * Hook后回调
     * @param callbackId Hook的ID
     * @param thisObj 调用对象
     * @param result 原方法返回值
     * @return 修改后的返回值（null表示不修改）
     */
    ParcelableObject onAfterHook(int callbackId, in ParcelableObject thisObj, in ParcelableObject result);
    
    /**
     * 异常回调
     * @param callbackId Hook的ID
     * @param thisObj 调用对象
     * @param throwable 异常
     */
    void onThrow(int callbackId, in ParcelableObject thisObj, in ParcelableObject throwable);
}