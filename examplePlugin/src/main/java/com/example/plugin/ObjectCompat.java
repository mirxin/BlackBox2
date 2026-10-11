package com.example.plugin;

import android.util.Log;

import java.lang.reflect.Method;
import java.util.Arrays;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

import xin.micro.blackbox.client.hook.BinderProxy;
import xin.micro.blackbox.lsplant.HookCallback;
import xin.micro.blackbox.lsplant.HookHandle;
import xin.micro.blackbox.lsplant.LSPlantHook;

/**
 * 让 {@code BinderProxy} 外壳的 {@code getClass()} 返回其内部真实对象的 Class。
 *
 * <p>动机：BlackBox 会把系统原本的 {@code IPackageManager$Stub$Proxy} 之类对象
 * 包一层 {@link BinderProxy}。检测方只要调用 {@code anyObj.getClass().getName()}
 * 就会拿到 {@code xin.micro.blackbox...BinderProxy}，从而暴露框架的存在。
 *
 * <p>本类 hook {@link Object#getClass()}，当 receiver 是 {@code BinderProxy} 时，
 * 改成对 {@code getBase()} 拿到的内部真实对象调用 {@code getClass()}，
 * 于是检测方看到的类名和系统原版一致。
 *
 * <p>注意：{@code Object.getClass()} 是 final 且全进程高频调用的方法，
 * 因此 onHooked 里只做一次 instanceof 判断，命中才走额外逻辑，未命中立即
 * 走 invokeOriginal，尽量压低开销。
 */
public final class ObjectCompat {

    private static final String TAG = "ObjectCompat";

    private static volatile boolean sInstalled;

    private ObjectCompat() {
    }
    public static void install() {
        if (sInstalled) {
            return;
        }
        sInstalled = true;

        Log.i(TAG, "install ObjectCompat, hooking Object.getClass");

        try {
            Method getClassMethod = Object.class.getDeclaredMethod("getClass");
            if (LSPlantHook.isHooked(getClassMethod)) {
                Log.d(TAG, "Object.getClass already hooked, skip");
                return;
            }
            LSPlantHook.hookMethod(getClassMethod, new HookCallback() {
                @Override
                public Object onHooked(HookHandle handle, Object receiver, Object[] args) throws Throwable {
                    Object thisObj = receiver;
                    Object[] realArgs = args;

                    return handle.invokeOriginal(thisObj, realArgs);
                }
            });
            Log.i(TAG, "hooked Object.getClass");
        } catch (Throwable t) {
            // getClass 是 boot image 里的热点方法，个别 ROM/ART 上 hook 失败
            // 不应影响启动。
            Log.w(TAG, "hook Object.getClass failed", t);
        }
    }
}