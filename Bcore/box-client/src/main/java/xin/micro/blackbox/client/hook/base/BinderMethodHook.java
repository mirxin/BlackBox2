package xin.micro.blackbox.client.hook.base;

import java.lang.reflect.Method;

import xin.micro.blackbox.share.process.ProcessCore;

public abstract class BinderMethodHook {
    protected Object beforeHook(Object[] args) {
        return null; //非null将作为返回值直接返回 并跳过call ori
    }

    protected Object afterHook(Object result) {
        return result; //可以修改结果
    }

    /**
     * Same as {@link #afterHook(Object)} but also receives the invoked {@link Method}; add
     * VirtualBox-style post-processing that needs the declared return type.
     */
    protected Object afterHook(Object result, Method method) {
        return afterHook(result);
    }

    protected boolean isEnable() {
        return ProcessCore.instance.isVirtualProcess();
    }
}
