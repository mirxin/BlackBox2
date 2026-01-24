// xin/micro/jvmhooklib/HookCallback.java
package xin.micro.jvmhooklib;

public abstract class HookCallback {
    /**
     * Hook前调用
     * @param thisObj 调用对象（静态方法为null）
     * @param args 参数数组
     * @return 修改后的参数，返回null表示不修改
     */
    public Object[] onBefore(Object thisObj, Object[] args) {
        return null;
    }
    
    /**
     * Hook后调用
     * @param thisObj 调用对象
     * @param result 原方法返回值
     * @return 修改后的返回值，返回null表示不修改
     */
    public Object onAfter(Object thisObj, Object result) {
        return null;
    }
    
    /**
     * 抛出异常时调用
     * @param thisObj 调用对象
     * @param throwable 异常
     */
    public void onThrow(Object thisObj, Throwable throwable) {
    }
}