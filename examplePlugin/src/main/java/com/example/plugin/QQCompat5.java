package com.example.plugin;

import android.app.Application;
import android.util.Log;

import org.luckypray.dexkit.query.FindMethod;
import org.luckypray.dexkit.query.matchers.MethodMatcher;

import java.lang.reflect.Constructor;
import java.lang.reflect.Method;
import java.util.List;
import java.util.concurrent.atomic.AtomicBoolean;

import xin.micro.blackbox.lsplant.HookCallback;
import xin.micro.blackbox.lsplant.HookHandle;
import xin.micro.blackbox.lsplant.LSPlantHook;

public final class QQCompat5 {

    private static final String TAG = "QQCompat5";
    private static final String MOBILE_QQ_PN = "com.tencent.mobileqq";
    private static final String TARGET_CLASS = "com.tencent.mobileqq.msf.service.c";

    private static final AtomicBoolean sInstalled = new AtomicBoolean(false);
    private static final long RETRY_INTERVAL_MS = 1000L;
    private static final int MAX_RETRIES = 30;

    private QQCompat5() {
    }

    public static void install(Application guestApplication) {
        if (sInstalled.get()) return;
        if (guestApplication != null
                && !MOBILE_QQ_PN.equals(guestApplication.getPackageName())) {
            Log.d(TAG, "not MobileQQ, skip");
            sInstalled.set(true);
            return;
        }

        Log.i(TAG, "QQCompat5 install starting, target: " + TARGET_CLASS);
        new Thread(() -> {
            try {
                installByDexKit(guestApplication);
            } catch (Throwable t) {
                Log.e(TAG, "install failed", t);
            }
            sInstalled.set(true);
            Log.i(TAG, "QQCompat5 install finished");
        }, "QQCompat5-DexKit").start();
    }

    private static void installByDexKit(Application guestApplication) {
        if (guestApplication == null) {
            Log.w(TAG, "guest application null");
            return;
        }

        int attempt = 0;
        while (true) {
            attempt++;
            try {
                // 策略调整：不查找 <init>，而是查找该类的任意普通方法，只为拿到 Class 对象
                // 这里使用一个宽松的匹配：只限定类名，不限方法名和返回类型
                List<Method> methods = DexKitScanner.findMethods(guestApplication,
                        FindMethod.create()
                                .searchPackages("com.tencent.mobileqq.msf.service")
                                .matcher(MethodMatcher.create()
                                        .declaredClass(TARGET_CLASS)
                                        // 不指定 .name("<init>")，避免触发 DexKit 的构造方法解析 bug
                                ));

                if (methods.isEmpty()) {
                    Log.w(TAG, "DexKit: no method found in " + TARGET_CLASS
                            + " (attempt " + attempt + ")");
                    if (attempt >= MAX_RETRIES) {
                        Log.w(TAG, "max retries reached, abort");
                        return;
                    }
                    Thread.sleep(RETRY_INTERVAL_MS);
                    continue;
                }

                // 从找到的普通方法中获取 Class
                Class<?> targetClass = methods.get(0).getDeclaringClass();
                Log.i(TAG, "DexKit: got Class " + targetClass.getName()
                        + " via method: " + methods.get(0).getName());

                // 通过反射获取所有构造方法
                Constructor<?>[] constructors = targetClass.getDeclaredConstructors();
                if (constructors.length == 0) {
                    Log.w(TAG, "no constructors found in " + TARGET_CLASS);
                    return;
                }

                int hooked = 0;
                for (Constructor<?> ctor : constructors) {
                    Log.i(TAG, "candidate constructor: " + ctor);
                    if (hookConstructor(ctor)) {
                        hooked++;
                    }
                }
                Log.i(TAG, "hooked " + hooked + "/" + constructors.length + " constructor(s)");
                return;

            } catch (InterruptedException ie) {
                Thread.currentThread().interrupt();
                return;
            } catch (Throwable t) {
                Log.e(TAG, "DexKit scan failed (attempt " + attempt + ")", t);
                if (attempt >= MAX_RETRIES) return;
                try {
                    Thread.sleep(RETRY_INTERVAL_MS);
                } catch (InterruptedException ie) {
                    Thread.currentThread().interrupt();
                    return;
                }
            }
        }
    }

    private static boolean hookConstructor(Constructor<?> ctor) {
        if (ctor == null) return false;

        try {
            if (LSPlantHook.isHooked(ctor)) {
                Log.i(TAG, "constructor already hooked: " + ctor);
                return true;
            }
            HookHandle handle = LSPlantHook.hookConstructor(ctor, createCallback());
            Log.i(TAG, "hooked constructor: " + ctor + " backup: " + handle.getBackupMethod());
            return true;
        } catch (Throwable t) {
            Log.w(TAG, "hook constructor failed: " + ctor, t);
            return false;
        }
    }

    private static HookCallback createCallback() {
        return new HookCallback() {
            @Override
            public Object onHooked(HookHandle handle, Object receiver, Object[] args)
                    throws Throwable {
                StringBuilder sb = new StringBuilder();
                sb.append("==== QQCompat5 constructor called: ").append(TARGET_CLASS).append(" ====\n");
                for (StackTraceElement element : Thread.currentThread().getStackTrace()) {
                    sb.append("\tat ").append(element).append("\n");
                }
                Log.d(TAG, sb.toString());
                return handle.invokeOriginal(receiver, args);
            }
        };
    }
}