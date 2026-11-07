package xin.micro.blackbox.client.hook;

import java.lang.reflect.Method;

import xin.micro.blackbox.share.process.ProcessCore;

/**
 * Created by Milk on 3/30/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public abstract class MethodHook {
    protected String getMethodName() {
        return null;
    }

    protected Object afterHook(Object result) throws Throwable {
        return result; //修改结果
    }

    protected Object beforeHook(Object who, Method method, Object[] args) throws Throwable {
        return null; //非null将作为返回值直接返回 并跳过call ori
    }

    //怎么call ori 需要手动实现
    protected abstract Object hook(Object who, Method method, Object[] args) throws Throwable;

    protected boolean isEnable() {
        return ProcessCore.getInstance().isVirtualProcess();
    }
}