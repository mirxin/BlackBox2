package com.example.plugin;

import android.app.Application;
import android.util.Log;

import org.luckypray.dexkit.query.FindMethod;
import org.luckypray.dexkit.query.matchers.MethodMatcher;

import java.lang.reflect.Method;
import java.lang.reflect.Modifier;
import java.util.List;
import java.util.UUID;
import java.util.concurrent.atomic.AtomicBoolean;

import xin.micro.blackbox.lsplant.HookCallback;
import xin.micro.blackbox.lsplant.HookHandle;
import xin.micro.blackbox.lsplant.LSPlantHook;

public final class QQCompat7 {

    private static final String TAG = "QQCompat7";
    private static final String LOGTAG_PACKET = "QQCompat7-packet";

    private static final String MOBILE_QQ_PN = "com.tencent.mobileqq";

    private static final AtomicBoolean sInstalled = new AtomicBoolean(false);

    private QQCompat7() {
    }

    // =====================================================================
    // 入口
    // =====================================================================

    public static void install(Application guestApplication) {
        if (sInstalled.get()) {
            return;
        }
        if (guestApplication != null
                && !MOBILE_QQ_PN.equals(guestApplication.getPackageName())) {
            Log.d(TAG, "not MobileQQ (" + guestApplication.getPackageName() + "), skip");
            sInstalled.set(true);
            return;
        }

        Log.i(TAG, "QQCompat7 (DexKit) install starting...");

        // DexKit 扫描会遍历整个 dex，放到后台线程避免卡访客主线程。
        new Thread(new Runnable() {
            @Override
            public void run() {
                try {
                    installByDexKit(guestApplication);
                } catch (Throwable t) {
                    Log.e(TAG, "installByDexKit failed", t);
                }
                sInstalled.set(true);
                Log.i(TAG, "QQCompat7 install finished");
            }
        }, "QQCompat7-DexKit").start();
    }

    // =====================================================================
    // DexKit 扫描 + LSPlant hook
    // =====================================================================
    private static final long RETRY_INTERVAL_MS = 1000L;
    private static final int MAX_RETRIES = 30; // or a finite limit like 30

    private static void installByDexKit(Application guestApplication) {
        if (guestApplication == null) {
            Log.w(TAG, "guest application null, abort");
            return;
        }

        int attempt = 0;
        while (true) {
            attempt++;
            try {
                List<Method> methods = DexKitScanner.findMethods(guestApplication,
                        FindMethod.create()
                                .searchPackages("com.tencent.qphone.base.remote")//.IMsfServiceCallbacker$Stub$Proxy
                                .matcher(MethodMatcher.create()
                                        .name("sendToServiceMsg")
                                        .returnType("int")));

                if (methods.isEmpty()) {
                    Log.w(TAG, "DexKit: addServicePushMsg not found (attempt " + attempt + "), retrying in "
                            + RETRY_INTERVAL_MS + "ms");
                    if (attempt >= MAX_RETRIES) {
                        Log.w(TAG, "DexKit: max retries reached, abort");
                        return;
                    }
                    Thread.sleep(RETRY_INTERVAL_MS);
                    continue;
                }

                Log.i(TAG, "DexKit: found " + methods.size() + " addServicePushMsg candidate(s) after "
                        + attempt + " attempt(s)");

                int hooked = 0;
                for (Method method : methods) {
                    String declClass = method.getDeclaringClass().getName();
                    Log.i(TAG, "DexKit candidate: " + declClass + "." + method);
                    if (hookAddServicePushMsg(method)) {
                        hooked++;
                    }
                }
                if (hooked == 0) {
                    Log.w(TAG, "no addServicePushMsg hooked");
                } else {
                    Log.i(TAG, "hooked " + hooked + " addServicePushMsg method(s)");
                }
                return; // success path done, exit loop

            } catch (InterruptedException ie) {
                Thread.currentThread().interrupt();
                Log.w(TAG, "DexKit scan interrupted, abort");
                return;
            } catch (Throwable t) {
                Log.e(TAG, "DexKit scan failed (attempt " + attempt + "), retrying in "
                        + RETRY_INTERVAL_MS + "ms", t);
                if (attempt >= MAX_RETRIES) {
                    Log.w(TAG, "DexKit: max retries reached, abort");
                    return;
                }
                try {
                    Thread.sleep(RETRY_INTERVAL_MS);
                } catch (InterruptedException ie) {
                    Thread.currentThread().interrupt();
                    return;
                }
            }
        }
    }

    // =====================================================================
    // LSPlant hook
    // =====================================================================

    private static boolean hookAddServicePushMsg(Method target) {
        if (target == null)
            return false;
        if (LSPlantHook.isHooked(target)) {
            Log.d(TAG, "already hooked: " + target);
            return false;
        }
        try {
            LSPlantHook.hookMethod(target, new HookCallback() {
                @Override
                public Object onHooked(HookHandle handle, Object receiver, Object[] args)
                        throws Throwable {

                    Log.d(TAG,"================StackStart===");
                    StringBuilder sb = new StringBuilder();
                    for (StackTraceElement element : Thread.currentThread().getStackTrace()) {
                        sb.append("\tat ").append(element).append("\n");
                    }
                    Log.d(TAG, sb.toString());
                    Log.d(TAG,"================StackEnd===");

                    return handle.invokeOriginal(receiver, args);
                }
            });
            Log.i(TAG, "hooked " + target.getDeclaringClass().getName()
                    + "." + target.getName());
            return true;
        } catch (Throwable t) {
            Log.w(TAG, "hook addServicePushMsg failed: " + target, t);
            return false;
        }
    }

}