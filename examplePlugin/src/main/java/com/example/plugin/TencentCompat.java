package com.example.plugin;

import android.app.Application;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;

import org.luckypray.dexkit.query.FindMethod;
import org.luckypray.dexkit.query.matchers.MethodMatcher;

import java.io.File;
import java.io.FileOutputStream;
import java.lang.reflect.Method;
import java.lang.reflect.Modifier;
import java.util.List;
import java.util.concurrent.atomic.AtomicBoolean;

import xin.micro.blackbox.lsplant.HookCallback;
import xin.micro.blackbox.lsplant.HookHandle;
import xin.micro.blackbox.lsplant.LSPlantHook;

/**
 * QQ 网络上报拦截 — LSPlant 版。
 *
 * <p>从 Xposed 版 {@code NetworkReportHook} 移植而来，功能对齐：
 * <ul>
 *   <li>拦截 {@code trpc.o3.report} / {@code trpc.o3.mobile_security} /
 *       {@code trpc.ilive_cdn.report} / {@code OidbSvc.0xd79} 等纯上报命令；</li>
 *   <li>登录关键命令（{@code wtlogin.*}、{@code turing}、{@code DeviceTokenV3}）不拦截；</li>
 *   <li>保留 {@code ChannelManager.sendMessage} 的 bin 落盘功能；</li>
 *   <li>保留 DexKit 兜底 + 类加载重试。</li>
 * </ul>
 *
 * <p><b>与 Xposed 版的关键差异</b>：Xposed 的 {@code param.setResult(x)} 会自动按
 * 原方法返回类型做拆箱/装箱；LSPlant 没有这个语义，回调返回的 {@code Object} 会被
 * 框架直接当作原方法返回值使用。因此这里必须<b>手动按原方法返回类型</b>给出正确类型的
 * 返回值，否则会触发 {@code ClassCastException} 或 {@code NullPointerException}
 * （自动拆箱 null）。下面用 {@link #safeBlockResult(Method)} 统一处理。
 */
public final class TencentCompat {

    private static final String TAG = "TencentCompat";

    // ===== 原有功能：ChannelManager.sendMessage 落盘 =====
    private static final String CHANNEL_CLASS = "com.tencent.mobileqq.channel.ChannelManager";
    private static final String CHANNEL_METHOD = "sendMessage";
    private static final String CHANNEL_HINT_PACKAGE = "com.tencent.mobileqq.channel";

    /** 类当时还没出现在 guest 的 dex 路径上（加固壳/动态 dex）时的重试节奏。 */
    private static final int MAX_ATTEMPTS = 20;
    private static final long RETRY_DELAY_MS = 500L;

    /** 只拦截纯遥测/上报命令，登录关键命令必须放行，否则进不去主界面。 */
    private static final String[] BLOCK_COMMANDS = {
            "trpc.o3.report",
            "trpc.o3.mobile_security",
            "trpc.ilive_cdn.report",
            "OidbSvc.0xd79"  // Device report
    };

    private static final AtomicBoolean sInstalled = new AtomicBoolean(false);
    private static volatile boolean sRetryScheduled;
    private static volatile boolean sDexKitStarted;
    private static volatile int sAttempt;

    private TencentCompat() {
    }

    // =====================================================================
    // 入口
    // =====================================================================

    /**
     * 用 guest 的 Application 安装全部 hook。
     *
     * @param guestApplication 访客进程的 {@code Application}（来自
     *                         {@code PluginEvent.AFTER_APPLICATION_CREATE} 的第三个参数）；
     *                         为 null 时退回插件自身的加载器（基本必然失败，仅用于兜底）。
     */
    public static void install(Application guestApplication) {
        if (sInstalled.get()) {
            return;
        }
        final ClassLoader classLoader = guestApplication != null
                && guestApplication.getClassLoader() != null
                ? guestApplication.getClassLoader()
                : TencentCompat.class.getClassLoader();

        // Hook 1: ChannelManager.sendMessage —— 原有落盘功能
        installChannelManagerHook(guestApplication, classLoader);

        // Hook 2: 网络上报拦截（对应 Xposed 版 NetworkReportHook）
        installNetworkReportHooks(guestApplication, classLoader);

        // Hook 3: TuringFD 风控
        installTuringFdHooks(classLoader);

        // Hook 4: Wlogin 设备指纹
        installWloginHook(classLoader);
    }

    // =====================================================================
    // Hook 1: ChannelManager.sendMessage（保留原有落盘功能）
    // =====================================================================

    private static void installChannelManagerHook(final Application guestApplication,
                                                   final ClassLoader classLoader) {
        try {
            // initialize=false：只解析类，不触发它的 <clinit>。
            Class<?> clazz = Class.forName(CHANNEL_CLASS, false, classLoader);
            Method target = clazz.getDeclaredMethod(CHANNEL_METHOD,
                    String.class, byte[].class, long.class);
            hookChannelSendMessage(target);
        } catch (ClassNotFoundException e) {
            // 两种情况：类被混淆了（字面名字永远不会命中），或者壳还没把 dex 挂上来。
            // DexKit 走前一种，重试走后一种，两条路并行推进。
            Log.w(TAG, "target class not available by name: " + CHANNEL_CLASS
                    + " (attempt " + (sAttempt + 1) + "/" + MAX_ATTEMPTS + "), trying DexKit");
            startDexKitFallback(guestApplication);
            scheduleRetry(guestApplication);
        } catch (NoSuchMethodException e) {
            Log.w(TAG, "target method not found: " + CHANNEL_CLASS + "." + CHANNEL_METHOD
                    + "(String, byte[], long)");
        } catch (Throwable t) {
            Log.w(TAG, "hook " + CHANNEL_METHOD + " failed", t);
        }
    }

    private static void hookChannelSendMessage(Method target) {
        if (target == null || LSPlantHook.isHooked(target)) {
            Log.d(TAG, CHANNEL_METHOD + " already hooked, skip");
            sInstalled.set(true);
            return;
        }
        try {
            LSPlantHook.hookMethod(target, new HookCallback() {
                @Override
                public Object onHooked(HookHandle handle, Object receiver, Object[] args)
                        throws Throwable {
                    String param0 = args.length > 0 && args[0] != null ? (String) args[0] : null;
                    byte[] param1 = args.length > 1 ? (byte[]) args[1] : null;
                    long param2 = args.length > 2 && args[2] != null ? (Long) args[2] : 0L;

                    Log.d(TAG, "sendMessage called: arg0=" + param0
                            + ", arg1.length=" + (param1 != null ? param1.length : "null")
                            + ", arg2=" + param2);

                    // ===== 保存 bin（原有功能）=====
                    if (param1 != null) {
                        try {
                            File dir = new File("/sdcard/Download/qq_report");
                            if (!dir.exists()) {
                                dir.mkdirs();
                            }
                            String name = "report_" + System.currentTimeMillis()
                                    + "_" + param1.length + ".bin";
                            File out = new File(dir, name);
                            FileOutputStream fos = new FileOutputStream(out);
                            fos.write(param1);
                            fos.flush();
                            fos.close();
                            Log.d(TAG, "saved: " + out.getAbsolutePath());
                        } catch (Throwable t) {
                            Log.e(TAG, "save bin failed", t);
                        }
                    }
                    // ==============================

                    // 关键：按原方法返回类型安全拦截，而不是 throw。
                    // 原实现 `throw new Exception("Just stop you")` 会让调用方走
                    // 异常分支，可能触发 QQ 的降级/重试逻辑，反而暴露 hook。
                    return safeBlockResult(target);
                }
            });
            sInstalled.set(true);
            Log.i(TAG, "hooked " + CHANNEL_METHOD + " on "
                    + target.getDeclaringClass().getName() + " successfully");
        } catch (Throwable t) {
            Log.w(TAG, "hook " + CHANNEL_METHOD + " failed", t);
        }
    }

    // =====================================================================
    // Hook 2: 网络上报拦截（对应 Xposed 版 NetworkReportHook）
    // =====================================================================

    private static void installNetworkReportHooks(Application guestApplication,
                                                   ClassLoader classLoader) {
        // Hook 2a: ChannelProxyExt.sendMessage / sendMessageInner / send
        for (String methodName : new String[]{"sendMessage", "sendMessageInner", "send"}) {
            hookAllMethods(classLoader,
                    "com.tencent.mobileqq.channel.ChannelProxyExt",
                    methodName,
                    new ReportBlockCallback("ChannelProxyExt"));
        }

        // Hook 2b: MsfCore.sendSsoMsg
        hookAllMethods(classLoader,
                "com.tencent.mobileqq.msf.core.MsfCore",
                "sendSsoMsg",
                new MsfCoreBlockCallback());
    }

    /** ChannelProxyExt 拦截：参数 0 是命令字符串。 */
    private static final class ReportBlockCallback implements  HookCallback {
        private final String tag;

        ReportBlockCallback(String tag) {
            this.tag = tag;
        }

        @Override
        public Object onHooked(HookHandle handle, Object receiver, Object[] args) throws Throwable {
            if (args.length < 1 || !(args[0] instanceof String)) {
                return handle.invokeOriginal(receiver, args);
            }
            String command = (String) args[0];
            if (!shouldBlock(command)) {
                return handle.invokeOriginal(receiver, args);
            }

            Method target = resolveTarget(handle);
            // 原始逻辑：如果返回类型是基本类型（非 void），不拦截，仅观察。
            // 因为设错类型的返回值会触发 ClassCastException。
            if (target != null && target.getReturnType().isPrimitive()
                    && target.getReturnType() != void.class) {
                Log.d(TAG, tag + " (not blocked, primitive return "
                        + target.getReturnType().getName() + "): " + command);
                return handle.invokeOriginal(receiver, args);
            }

            Log.i(TAG, "Blocked " + tag + ": " + command);

            // 注入伪响应（与原 Xposed 版一致）：让上层以为收到了空回复。
            try {
                Class<?> cmClass = Class.forName(
                        "com.tencent.mobileqq.channel.ChannelManager",
                        false, receiver != null
                                ? receiver.getClass().getClassLoader()
                                : TencentCompat.class.getClassLoader());
                Object channelManager = cmClass.getMethod("getInstance").invoke(null);
                cmClass.getMethod("onNativeReceive", String.class, byte[].class, long.class)
                        .invoke(channelManager, command, new byte[0], 0L);
            } catch (Throwable t) {
                // 注入失败不影响拦截本身
                Log.d(TAG, "inject fake response failed: " + t);
            }

            return safeBlockResult(target);
        }
    }

    /** MsfCore 拦截：参数 0 是 ToServiceMsg，命令要通过 getServiceCmd() 拿。 */
    private static final class MsfCoreBlockCallback implements HookCallback {
        @Override
        public Object onHooked(HookHandle handle, Object receiver, Object[] args) throws Throwable {
            if (args.length < 1 || args[0] == null) {
                return handle.invokeOriginal(receiver, args);
            }
            Object toServiceMsg = args[0];
            String command = null;
            try {
                Object cmdObj = toServiceMsg.getClass()
                        .getMethod("getServiceCmd").invoke(toServiceMsg);
                command = cmdObj == null ? null : cmdObj.toString();
            } catch (Throwable ignored) {
            }

            if (!shouldBlock(command)) {
                return handle.invokeOriginal(receiver, args);
            }

            Method target = resolveTarget(handle);
            Class<?> returnType = target != null ? target.getReturnType() : void.class;

            // 与原 Xposed 版一致：按返回类型安全返回。
            if (returnType == int.class) {
                int seq = 0;
                try {
                    Object s = toServiceMsg.getClass()
                            .getMethod("getRequestSsoSeq").invoke(toServiceMsg);
                    if (s instanceof Number) {
                        seq = ((Number) s).intValue();
                    }
                } catch (Throwable ignored) {
                }
                Log.i(TAG, "Blocked MsfCore: " + command);
                return seq;
            } else if (returnType == long.class) {
                long seq = 0L;
                try {
                    Object s = toServiceMsg.getClass()
                            .getMethod("getRequestSsoSeq").invoke(toServiceMsg);
                    if (s instanceof Number) {
                        seq = ((Number) s).longValue();
                    }
                } catch (Throwable ignored) {
                }
                Log.i(TAG, "Blocked MsfCore: " + command);
                return seq;
            } else if (returnType == void.class) {
                Log.i(TAG, "Blocked MsfCore: " + command);
                return null;
            } else {
                // 未知返回类型，仅观察，不冒险。
                Log.d(TAG, "MsfCore (not blocked, return type "
                        + returnType.getName() + "): " + command);
                return handle.invokeOriginal(receiver, args);
            }
        }
    }

    // =====================================================================
    // Hook 3: TuringFD 风控（对应 Xposed 版 hookTuringFD）
    // =====================================================================

    private static void installTuringFdHooks(ClassLoader classLoader) {
        String[] turingClasses = {
                "com.tencent.turingfd.sdk.xq.Pomegranate",
                "com.tencent.turingfd.sdk.xq.Blueberry",
                "com.tencent.turingcam.oqKCa"
        };
        for (String className : turingClasses) {
            // Xposed 版 hook 的是方法名 "a"。LSPlant 同样按方法名匹配所有重载。
            hookAllMethods(classLoader, className, "a", new HookCallback() {
                @Override
                public Object onHooked(HookHandle handle, Object receiver, Object[] args)
                        throws Throwable {
                    // 与原版一致：直接返回 null，阻断 TuringFD 初始化/上报。
                    Method target = resolveTarget(handle);
                    if (target != null && target.getReturnType().isPrimitive()
                            && target.getReturnType() != void.class) {
                        // 基本类型返回 null 会 NPE，改为返回 0/false。
                        return safeBlockResult(target);
                    }
                    return null;
                }
            });
        }
    }

    // =====================================================================
    // Hook 4: Wlogin 设备指纹（对应 Xposed 版 hookWlogin）
    // =====================================================================

    private static void installWloginHook(ClassLoader classLoader) {
        hookAllMethods(classLoader,
                "oicq.wlogin_sdk.request.w",
                "h",
                new HookCallback() {
                    @Override
                    public Object onHooked(HookHandle handle, Object receiver, Object[] args)
                            throws Throwable {
                        // 原版是 afterHookedMethod，这里调用原方法后记日志。
                        Object result = handle.invokeOriginal(receiver, args);
                        Log.d(TAG, "Intercepted Wlogin device fingerprint");
                        return result;
                    }
                });
    }

    // =====================================================================
    // 工具方法
    // =====================================================================

    /** 判断命令是否命中拦截白名单。 */
    private static boolean shouldBlock(String command) {
        if (command == null) {
            return false;
        }
        for (String blockCmd : BLOCK_COMMANDS) {
            if (command.contains(blockCmd)) {
                return true;
            }
        }
        return false;
    }

    /**
     * 按原方法返回类型给出「安全默认值」，用于拦截时作为返回值。
     *
     * <p>这是 Xposed {@code param.setResult(x)} 语义的 LSPlant 手动实现：
     * <ul>
     *   <li>{@code void} → {@code null}（LSPlant 对 void 方法会忽略返回值）</li>
     *   <li>{@code boolean} → {@code false}</li>
     *   <li>{@code byte/short/int/char/long/float/double} → 0</li>
     *   <li>引用类型 → {@code null}</li>
     * </ul>
     * 对于已知「拦截不安全」的基本类型，调用方应先自行判断并放行。
     */
    private static Object safeBlockResult(Method target) {
        if (target == null) {
            return null;
        }
        Class<?> rt = target.getReturnType();
        if (rt == void.class) {
            return null;
        }
        if (rt == boolean.class) {
            return false;
        }
        if (rt == int.class) {
            return 0;
        }
        if (rt == long.class) {
            return 0L;
        }
        if (rt == short.class) {
            return (short) 0;
        }
        if (rt == byte.class) {
            return (byte) 0;
        }
        if (rt == char.class) {
            return (char) 0;
        }
        if (rt == float.class) {
            return 0f;
        }
        if (rt == double.class) {
            return 0d;
        }
        return null;
    }

    /**
     * 从 HookHandle 反推被 hook 的 Method。LSPlant 的 API 不保证一定提供，
     * 这里做兼容尝试：优先 {@code handle.getMethod()}，其次 {@code handle.getMember()}。
     */
    private static Method resolveTarget(HookHandle handle) {
        try {
            Object m = handle.getClass().getMethod("getMethod").invoke(handle);
            if (m instanceof Method) {
                return (Method) m;
            }
        } catch (Throwable ignored) {
        }
        try {
            Object m = handle.getClass().getMethod("getMember").invoke(handle);
            if (m instanceof Method) {
                return (Method) m;
            }
        } catch (Throwable ignored) {
        }
        return null;
    }

    /**
     * 按「类名 + 方法名」hook 该类的所有匹配重载。
     * 对应 Xposed 的 {@code XposedHelpers.findAndHookMethod} 对每个重载分别 hook。
     */
    private static void hookAllMethods(ClassLoader classLoader, String className,
                                       String methodName, HookCallback callback) {
        try {
            Class<?> clazz = Class.forName(className, false, classLoader);
            int count = 0;
            for (Method m : clazz.getDeclaredMethods()) {
                if (!m.getName().equals(methodName)) {
                    continue;
                }
                try {
                    if (LSPlantHook.isHooked(m)) {
                        continue;
                    }
                    LSPlantHook.hookMethod(m, callback);
                    count++;
                    Log.i(TAG, "hooked " + className + "." + methodName
                            + "(" + describeParams(m) + ")");
                } catch (Throwable t) {
                    Log.w(TAG, "hook " + className + "." + methodName + " failed", t);
                }
            }
            if (count == 0) {
                Log.d(TAG, "no hookable method: " + className + "." + methodName);
            }
        } catch (ClassNotFoundException e) {
            // 该类在当前 QQ 版本不存在，静默跳过。
            Log.d(TAG, "class not found, skip: " + className);
        } catch (Throwable t) {
            Log.w(TAG, "hookAllMethods " + className + "." + methodName + " failed", t);
        }
    }

    private static String describeParams(Method m) {
        StringBuilder sb = new StringBuilder();
        Class<?>[] ps = m.getParameterTypes();
        for (int i = 0; i < ps.length; i++) {
            if (i > 0) {
                sb.append(", ");
            }
            sb.append(ps[i].getSimpleName());
        }
        if (Modifier.isStatic(m.getModifiers())) {
            sb.append(") [static]");
        }
        return sb.toString();
    }

    // =====================================================================
    // DexKit 兜底 + 重试（保留原有逻辑）
    // =====================================================================

    /**
     * 类名被混淆时用 DexKit 解析访客 APK 定位目标方法。DexKit 要遍历整个 dex，
     * 只做一次，放到后台线程，避免卡住访客进程的主线程。
     */
    private static void startDexKitFallback(final Application guestApplication) {
        if (guestApplication == null || sDexKitStarted) {
            return;
        }
        sDexKitStarted = true;
        new Thread(new Runnable() {
            @Override
            public void run() {
                if (sInstalled.get()) {
                    return;
                }
                Method target = findChannelSendMessage(guestApplication);
                if (target == null) {
                    Log.w(TAG, "DexKit could not locate " + CHANNEL_METHOD
                            + "(String, byte[], long) in " + guestApplication.getPackageName());
                    return;
                }
                hookChannelSendMessage(target);
            }
        }, "TencentCompat-DexKit").start();
    }

    private static Method findChannelSendMessage(Application guestApplication) {
        List<Method> candidates = DexKitScanner.findMethods(guestApplication,
                FindMethod.create()
                        .searchPackages("com.tencent.mobileqq")
                        .matcher(MethodMatcher.create()
                                .name(CHANNEL_METHOD)
                                .paramTypes(String.class, byte[].class, long.class)
                                .returnType("void")));

        Log.i(TAG, "DexKit matched " + candidates.size() + " candidate(s) for "
                + CHANNEL_METHOD + "(String, byte[], long)");

        Method best = null;
        for (Method candidate : candidates) {
            String declaredClass = candidate.getDeclaringClass().getName();
            Log.i(TAG, "candidate: " + candidate + " @ " + declaredClass);
            if (best == null) {
                best = candidate;
            }
            if (declaredClass.startsWith(CHANNEL_HINT_PACKAGE)) {
                return candidate;
            }
        }
        return best;
    }

    private static void scheduleRetry(final Application guestApplication) {
        if (sRetryScheduled || sAttempt >= MAX_ATTEMPTS) {
            if (sAttempt >= MAX_ATTEMPTS) {
                Log.w(TAG, "give up hooking " + CHANNEL_CLASS + " after "
                        + MAX_ATTEMPTS + " attempts");
            }
            return;
        }
        sRetryScheduled = true;
        new Handler(Looper.getMainLooper()).postDelayed(new Runnable() {
            @Override
            public void run() {
                sRetryScheduled = false;
                if (sInstalled.get()) {
                    return;
                }
                sAttempt++;
                install(guestApplication);
            }
        }, RETRY_DELAY_MS);
    }
}