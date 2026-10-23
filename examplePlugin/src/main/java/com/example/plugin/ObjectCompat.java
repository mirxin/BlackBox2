package com.example.plugin;

import android.util.Log;

import java.lang.reflect.Method;

import xin.micro.blackbox.client.hook.BinderProxy;
import xin.micro.blackbox.lsplant.HookCallback;
import xin.micro.blackbox.lsplant.HookHandle;
import xin.micro.blackbox.lsplant.LSPlantHook;

public final class ObjectCompat {

    private static final String TAG = "ObjectCompat";

    private static volatile boolean sInstalled;
    private static final ThreadLocal<Boolean> sInHook = new ThreadLocal<>();

    private ObjectCompat() {
    }

    public static void install() {
        if (sInstalled) {
            return;
        }
        sInstalled = true;

        hookGetClass();
        hookToString();
    }

    private static void hookGetClass() {
        try {
            Method getClassMethod = Object.class.getDeclaredMethod("getClass");
            if (LSPlantHook.isHooked(getClassMethod)) {
                Log.d(TAG, "Object.getClass already hooked, skip");
                return;
            }
            LSPlantHook.hookMethod(getClassMethod, new HookCallback() {
                @Override
                public Object onHooked(HookHandle handle, Object receiver, Object[] args) throws Throwable {
                    if (Boolean.TRUE.equals(sInHook.get())) {
                        return handle.invokeOriginal(receiver, args);
                    }
                    sInHook.set(Boolean.TRUE);
                    try {
                        Object thisObj = receiver;
                        if (thisObj.getClass() == BinderProxy.class) {
                            return ((BinderProxy) thisObj).getBase().getClass();
                        }
                        return handle.invokeOriginal(thisObj, args);
                    } finally {
                        sInHook.remove();
                    }
                }
            });
            Log.i(TAG, "hooked Object.getClass");
        } catch (Throwable t) {
            Log.w(TAG, "hook Object.getClass failed", t);
        }
    }

    private static void hookToString() {
        try {
            Method toStringMethod = Object.class.getDeclaredMethod("toString");
            if (LSPlantHook.isHooked(toStringMethod)) {
                Log.d(TAG, "Object.toString already hooked, skip");
                return;
            }
            LSPlantHook.hookMethod(toStringMethod, new HookCallback() {
                @Override
                public Object onHooked(HookHandle handle, Object receiver, Object[] args) throws Throwable {
                    if (Boolean.TRUE.equals(sInHook.get())) {
                        return handle.invokeOriginal(receiver, args);
                    }
                    sInHook.set(Boolean.TRUE);
                    try {
                        Object thisObj = receiver;
                        if (thisObj.getClass() == BinderProxy.class) {
                            Object base = ((BinderProxy) thisObj).getBase();
                            // 直接调用真实对象的 toString()，得到与系统原版一致的字符串
                            return base.toString();
                        }
                        return handle.invokeOriginal(thisObj, args);
                    } finally {
                        sInHook.remove();
                    }
                }
            });
            Log.i(TAG, "hooked Object.toString");
        } catch (Throwable t) {
            Log.w(TAG, "hook Object.toString failed", t);
        }
    }
}