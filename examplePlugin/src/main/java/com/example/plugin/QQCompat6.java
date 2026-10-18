package com.example.plugin;

import android.app.Application;
import android.util.Log;

import org.luckypray.dexkit.query.FindMethod;
import org.luckypray.dexkit.query.matchers.MethodMatcher;

import java.lang.reflect.Method;
import java.util.List;
import java.util.concurrent.atomic.AtomicBoolean;

import xin.micro.blackbox.lsplant.HookCallback;
import xin.micro.blackbox.lsplant.HookHandle;
import xin.micro.blackbox.lsplant.LSPlantHook;

public final class QQCompat6 {

    private static final String TAG = "QQCompat6";
    private static final String MOBILE_QQ_PN = "com.tencent.mobileqq";
    private static final String TARGET_CLASS = "com.tencent.mobileqq.msf.service.d";
    private static final String TARGET_METHOD = "a";

    private static final AtomicBoolean sInstalled = new AtomicBoolean(false);
    private static final long RETRY_INTERVAL_MS = 1000L;
    private static final int MAX_RETRIES = 30;

    private QQCompat6() {
    }

    public static void install(Application guestApplication) {
        if (sInstalled.get()) return;
        if (guestApplication != null
                && !MOBILE_QQ_PN.equals(guestApplication.getPackageName())) {
            Log.d(TAG, "not MobileQQ, skip");
            sInstalled.set(true);
            return;
        }

        Log.i(TAG, "QQCompat6 install starting, target: " + TARGET_CLASS + "." + TARGET_METHOD);
        new Thread(() -> {
            try {
                installByDexKit(guestApplication);
            } catch (Throwable t) {
                Log.e(TAG, "install failed", t);
            }
            sInstalled.set(true);
            Log.i(TAG, "QQCompat6 install finished");
        }, "QQCompat6-DexKit").start();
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
                // 按 类名 + 方法名 + 参数类型 精确匹配
                List<Method> methods = DexKitScanner.findMethods(guestApplication,
                        FindMethod.create()
                                .searchPackages("com.tencent.mobileqq.msf.service")
                                .matcher(MethodMatcher.create()
                                        .declaredClass(TARGET_CLASS)
                                        .name(TARGET_METHOD)
                                        .paramTypes(
                                                "java.lang.String",
                                                "java.lang.String",
                                                "com.tencent.qphone.base.remote.IMsfServiceCallbacker",
                                                "int"
                                        )
                                        .returnType("void")
                                ));

                if (methods.isEmpty()) {
                    Log.w(TAG, "DexKit: method not found (attempt " + attempt + ")");
                    if (attempt >= MAX_RETRIES) {
                        Log.w(TAG, "max retries reached, abort");
                        return;
                    }
                    Thread.sleep(RETRY_INTERVAL_MS);
                    continue;
                }

                Log.i(TAG, "DexKit: found " + methods.size() + " candidate(s) after "
                        + attempt + " attempt(s)");

                int hooked = 0;
                for (Method method : methods) {
                    Log.i(TAG, "candidate: " + method);
                    if (hookTarget(method)) {
                        hooked++;
                    }
                }
                Log.i(TAG, "hooked " + hooked + "/" + methods.size() + " method(s)");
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

    private static boolean hookTarget(Method target) {
        if (target == null) return false;

        try {
            if (LSPlantHook.isHooked(target)) {
                Log.i(TAG, "already hooked: " + target);
                return true;
            }

            LSPlantHook.hookMethod(target, new HookCallback() {
                @Override
                public Object onHooked(HookHandle handle, Object receiver, Object[] args)
                        throws Throwable {

                    StringBuilder sb = new StringBuilder();
                    sb.append("==== QQCompat6 method called: ")
                      .append(TARGET_CLASS).append(".").append(TARGET_METHOD).append(" ====\n");

                    // 打印参数
                    if (args != null) {
                        for (int i = 0; i < args.length; i++) {
                            sb.append("\targ[").append(i).append("] = ").append(args[i]).append("\n");
                        }
                    }

                    // 打印堆栈
                    sb.append("---- stack ----\n");
                    for (StackTraceElement element : Thread.currentThread().getStackTrace()) {
                        sb.append("\tat ").append(element).append("\n");
                    }

                    Log.d(TAG, sb.toString());

                    return handle.invokeOriginal(receiver, args);
                }
            });

            Log.i(TAG, "hooked " + target);
            return true;
        } catch (Throwable t) {
            Log.w(TAG, "hook failed: " + target, t);
            return false;
        }
    }
}