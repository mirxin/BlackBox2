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

/**
 * QQ NT 内核 MSF 推送抓包 — DexKit + LSPlant 版。
 *
 * <p>
 * 不硬编码 {@code IQQNTWrapperSession$CppProxy} 的类名，改用 DexKit 在访客 APK 的
 * dex 里扫描：
 * 
 * <pre>
 *   void onMsfPush(String, byte[], PushExtraInfo)
 * </pre>
 * 
 * 声明点，再反射拿到 {@link Method} 交给 LSPlant 挂 native hook。
 *
 * <p>
 * 适用场景：QQ 版本升级后 {@code CppProxy} 的包名/类名被改，硬编码路径失效。
 */
public final class QQCompat2 {

    private static final String TAG = "QQCompat2";
    private static final String LOGTAG_PACKET = "QQCompat2-packet";

    private static final String MOBILE_QQ_PN = "com.tencent.mobileqq";

    private static final AtomicBoolean sInstalled = new AtomicBoolean(false);

    private QQCompat2() {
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

        Log.i(TAG, "QQCompat2 (DexKit) install starting...");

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
                Log.i(TAG, "QQCompat2 install finished");
            }
        }, "QQCompat2-DexKit").start();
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
                FindMethod query = FindMethod.create()
                        // .searchPackages(MOBILE_QQ_PN)
                        .matcher(MethodMatcher.create()
                                .name("onMsfPush")
                                // .paramTypes(String.class, byte[].class, null)
                                .returnType("void"));
                List<Method> methods = DexKitScanner.findMethods(guestApplication, query);

                if (methods.isEmpty()) {
                    Log.w(TAG, "DexKit: onMsfPush not found (attempt " + attempt + "), retrying in "
                            + RETRY_INTERVAL_MS + "ms");
                    if (attempt >= MAX_RETRIES) {
                        Log.w(TAG, "DexKit: max retries reached, abort");
                        return;
                    }
                    Thread.sleep(RETRY_INTERVAL_MS);
                    continue;
                }

                Log.i(TAG, "DexKit: found " + methods.size() + " onMsfPush candidate(s) after "
                        + attempt + " attempt(s)");

                int hooked = 0;
                for (Method method : methods) {
                    String declClass = method.getDeclaringClass().getName();
                    Log.i(TAG, "DexKit candidate: " + declClass + "." + method);
                    if (hookOnMsfPush(method)) {
                        hooked++;
                    }
                }
                if (hooked == 0) {
                    Log.w(TAG, "no onMsfPush hooked");
                } else {
                    Log.i(TAG, "hooked " + hooked + " onMsfPush method(s)");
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

    private static boolean hookOnMsfPush(Method target) {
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
                    try {
                        logOnMsfPush(args);
                    } catch (Throwable t) {
                        Log.w(LOGTAG_PACKET, "log onMsfPush failed", t);
                    }
                    StringBuilder sb = new StringBuilder();
                    for (StackTraceElement element : Thread.currentThread().getStackTrace()) {
                        sb.append("\tat ").append(element).append("\n");
                    }
                    Log.d(TAG, sb.toString());

                    return handle.invokeOriginal(receiver, args);
                }
            });
            Log.i(TAG, "hooked " + target.getDeclaringClass().getName()
                    + "." + target.getName()
                    + "(" + describeParams(target) + ")");
            return true;
        } catch (Throwable t) {
            Log.w(TAG, "hook onMsfPush failed: " + target, t);
            return false;
        }
    }

    // =====================================================================
    // 日志打印
    // =====================================================================

    private static void logOnMsfPush(Object[] args) {
        String cmd = args.length > 0 && args[0] instanceof String ? (String) args[0] : null;
        byte[] payload = args.length > 1 ? (byte[]) args[1] : null;
        Object extra = args.length > 2 ? args[2] : null;

        String extraStr = dumpPushExtraInfo(extra);
        int len = payload != null ? payload.length : 0;

        boolean fullDump = cmd != null
                && (cmd.startsWith("wtlogin.")
                        || cmd.startsWith("trpc.")
                        || cmd.startsWith("OidbSvc")
                        || cmd.startsWith("MessageSvc")
                        || cmd.startsWith("ConfigPush"));

        if (fullDump) {
            log(LOGTAG_PACKET, "onMsfPush ->" +
                    "cmd:" + cmd + "|" +
                    "payloadLen:" + len + "|" +
                    "extra:" + extraStr + "|" +
                    "payload:" + bytesToHex(payload) + "|");
        } else {
            log(LOGTAG_PACKET, "onMsfPush ->" +
                    "cmd:" + cmd + "|" +
                    "payloadLen:" + len + "|" +
                    "extra:" + extraStr + "|" +
                    "payloadHead:" + bytesToHex(payload, 64) + "|");
        }
    }

    private static String dumpPushExtraInfo(Object extra) {
        if (extra == null) {
            return "null";
        }
        StringBuilder sb = new StringBuilder();
        sb.append(extra.getClass().getSimpleName()).append("{");
        try {
            java.lang.reflect.Field[] fields = extra.getClass().getDeclaredFields();
            boolean first = true;
            for (java.lang.reflect.Field f : fields) {
                if (Modifier.isStatic(f.getModifiers()))
                    continue;
                try {
                    f.setAccessible(true);
                    Object v = f.get(extra);
                    if (!first)
                        sb.append(", ");
                    sb.append(f.getName()).append("=").append(fieldToString(v));
                    first = false;
                } catch (Throwable t) {
                    if (!first)
                        sb.append(", ");
                    sb.append(f.getName()).append("=<err>");
                    first = false;
                }
            }
        } catch (Throwable t) {
            sb.append("<dump failed>");
        }
        sb.append("}");
        return sb.toString();
    }

    private static String fieldToString(Object v) {
        if (v == null)
            return "null";
        if (v instanceof byte[])
            return "hex[" + ((byte[]) v).length + "]:" + bytesToHex((byte[]) v, 64);
        if (v instanceof Object[])
            return java.util.Arrays.toString((Object[]) v);
        if (v instanceof int[])
            return java.util.Arrays.toString((int[]) v);
        if (v instanceof long[])
            return java.util.Arrays.toString((long[]) v);
        if (v instanceof short[])
            return java.util.Arrays.toString((short[]) v);
        if (v instanceof boolean[])
            return java.util.Arrays.toString((boolean[]) v);
        if (v instanceof char[])
            return java.util.Arrays.toString((char[]) v);
        if (v instanceof float[])
            return java.util.Arrays.toString((float[]) v);
        if (v instanceof double[])
            return java.util.Arrays.toString((double[]) v);
        return String.valueOf(v);
    }

    // =====================================================================
    // 工具方法
    // =====================================================================

    private static String describeParams(Method m) {
        StringBuilder sb = new StringBuilder();
        Class<?>[] ps = m.getParameterTypes();
        for (int i = 0; i < ps.length; i++) {
            if (i > 0)
                sb.append(", ");
            sb.append(ps[i].getSimpleName());
        }
        if (Modifier.isNative(m.getModifiers()))
            sb.append(") [native]");
        else if (Modifier.isStatic(m.getModifiers()))
            sb.append(") [static]");
        return sb.toString();
    }

    final static int limit = 1023 * 3;

    public static void log(String msg) {
        log(TAG, msg);
    }

    public static void log(String tag, String msg) {
        String uuid = UUID.randomUUID().toString();
        if (msg == null)
            msg = "null";
        if (msg.length() > limit) {
            while (msg.length() > limit) {
                Log.i(tag, "uuid:" + uuid + ":" + msg.substring(0, limit));
                msg = msg.substring(limit);
            }
            Log.i(tag, "uuid:" + uuid + ":" + msg);
        } else {
            Log.i(tag, msg);
        }
    }

    private final static char[] hexArray = "0123456789ABCDEF".toCharArray();

    public static String bytesToHex(byte[] bytes) {
        if (bytes == null)
            return "null";
        char[] hexChars = new char[bytes.length * 2];
        for (int j = 0; j < bytes.length; j++) {
            int v = bytes[j] & 0xFF;
            hexChars[j * 2] = hexArray[v >>> 4];
            hexChars[j * 2 + 1] = hexArray[v & 0x0F];
        }
        return new String(hexChars);
    }

    public static String bytesToHex(byte[] bytes, int maxBytes) {
        if (bytes == null)
            return "null";
        int n = Math.min(bytes.length, maxBytes);
        byte[] head = new byte[n];
        System.arraycopy(bytes, 0, head, 0, n);
        return bytesToHex(head) + (bytes.length > n ? "...(" + bytes.length + ")" : "");
    }
}