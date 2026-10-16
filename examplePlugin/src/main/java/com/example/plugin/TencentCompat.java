package com.example.plugin;

import android.app.Application;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;

import java.lang.reflect.Method;

import xin.micro.blackbox.lsplant.HookCallback;
import xin.micro.blackbox.lsplant.HookHandle;
import xin.micro.blackbox.lsplant.LSPlantHook;

/**
 * Hook QQ 的 ChannelManager.sendMessage 方法。
 *
 * <p>目标方法签名：{@code sendMessage(String, byte[], long)}。
 * 调用原方法时会走 {@code handle.invokeOriginal}，在回调前后可以插入自定义逻辑。
 *
 * <p><b>两条定位路径</b>：
 * <ol>
 *   <li>快速路径：用 guest 的 {@code ClassLoader} 直接 {@code Class.forName} 字面类名。
 *       类名没被混淆时最快。</li>
 *   <li>兜底路径：类名被混淆 / 类还不在 dex 路径上时，交给 {@link DexKitScanner} 用 DexKit
 *       解析访客 APK，按包名 + 方法名 + 参数类型定位。DexKit 读的是磁盘上的 APK，
 *       所以不受“类何时被加载”影响。</li>
 * </ol>
 *
 * <p><b>类加载器</b>：本插件运行在插件自己的 {@code DexClassLoader} 里，它的父加载器是
 * box-client（宿主）的加载器，<b>看不到访客 APK 里的类</b>。因此这里绝不能直接
 * {@code Class.forName("com.tencent.mobileqq.channel.ChannelManager")}——那必然抛
 * {@code ClassNotFoundException}，也就是日志里的 {@code VA-TencentCompat: hook sendMessage failed}。
 * 必须使用 {@code AFTER_APPLICATION_CREATE} 事件带下来的 guest
 * {@code Application.getClassLoader()}。
 */
public final class TencentCompat {

    private static final String TAG = "TencentCompat";

    private static final String TARGET_CLASS = "com.tencent.mobileqq.channel.ChannelManager";
    private static final String TARGET_METHOD = "sendMessage";

    /** 类当时还没出现在 guest 的 dex 路径上（加固壳/动态 dex）时的重试节奏。 */
    private static final int MAX_ATTEMPTS = 20;
    private static final long RETRY_DELAY_MS = 500L;

    private static volatile boolean sInstalled;
    private static volatile boolean sRetryScheduled;
    private static volatile boolean sDexKitStarted;
    private static int sAttempt;

    private TencentCompat() {
    }

    /**
     * 用 guest 的 Application 安装 hook。
     *
     * @param guestApplication 访客进程的 {@code Application}（来自
     *                         {@code PluginEvent.AFTER_APPLICATION_CREATE} 的第三个参数）；
     *                         为 null 时退回插件自身的加载器（基本必然失败，仅用于兜底）。
     */
    public static void install(Application guestApplication) {
        if (sInstalled) {
            return;
        }
        final ClassLoader classLoader = guestApplication != null
                && guestApplication.getClassLoader() != null
                ? guestApplication.getClassLoader()
                : TencentCompat.class.getClassLoader();

        try {
            // initialize=false：只解析类，不触发它的 <clinit>。
            Class<?> clazz = Class.forName(TARGET_CLASS, false, classLoader);
            Method target = clazz.getDeclaredMethod(TARGET_METHOD,
                    String.class, byte[].class, long.class);
            hook(target);
        } catch (ClassNotFoundException e) {
            // 两种情况：类被混淆了（字面名字永远不会命中），或者壳还没把 dex 挂上来。
            // DexKit 走前一种，重试走后一种，两条路并行推进。
            Log.w(TAG, "target class not available by name: " + TARGET_CLASS
                    + " (attempt " + (sAttempt + 1) + "/" + MAX_ATTEMPTS + "), trying DexKit");
            startDexKitFallback(guestApplication);
            scheduleRetry(guestApplication);
        } catch (NoSuchMethodException e) {
            Log.w(TAG, "target method not found: " + TARGET_CLASS + "." + TARGET_METHOD
                    + "(String, byte[], long)");
        } catch (Throwable t) {
            Log.w(TAG, "hook " + TARGET_METHOD + " failed", t);
        }
    }

    private static synchronized void hook(Method target) {
        if (sInstalled || target == null) {
            return;
        }
        try {
            if (LSPlantHook.isHooked(target)) {
                Log.d(TAG, TARGET_METHOD + " already hooked, skip");
                sInstalled = true;
                return;
            }

            LSPlantHook.hookMethod(target, new HookCallback() {
                @Override
                public Object onHooked(HookHandle handle, Object receiver, Object[] args) throws Throwable {
                    // args[0] = String, args[1] = byte[], args[2] = long
                    String param0 = args[0] != null ? (String) args[0] : null;
                    byte[] param1 = args.length > 1 ? (byte[]) args[1] : null;
                    long param2 = args.length > 2 ? (long) args[2] : 0L;

                    Log.d(TAG, "sendMessage called: arg0=" + param0
                            + ", arg1.length=" + (param1 != null ? param1.length : "null")
                            + ", arg2=" + param2);

                    return handle.invokeOriginal(receiver, args);
                }
            });

            sInstalled = true;
            Log.i(TAG, "hooked " + TARGET_METHOD + " on "
                    + target.getDeclaringClass().getName() + " successfully");
        } catch (Throwable t) {
            Log.w(TAG, "hook " + TARGET_METHOD + " failed", t);
        }
    }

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
                if (sInstalled) {
                    return;
                }
                Method target = DexKitScanner.findChannelSendMessage(guestApplication);
                if (target == null) {
                    Log.w(TAG, "DexKit could not locate " + TARGET_METHOD
                            + "(String, byte[], long) in " + guestApplication.getPackageName());
                    return;
                }
                hook(target);
            }
        }, "TencentCompat-DexKit").start();
    }

    private static void scheduleRetry(final Application guestApplication) {
        if (sRetryScheduled || sAttempt >= MAX_ATTEMPTS) {
            if (sAttempt >= MAX_ATTEMPTS) {
                Log.w(TAG, "give up hooking " + TARGET_CLASS + " after "
                        + MAX_ATTEMPTS + " attempts");
            }
            return;
        }
        sRetryScheduled = true;
        new Handler(Looper.getMainLooper()).postDelayed(new Runnable() {
            @Override
            public void run() {
                sRetryScheduled = false;
                if (sInstalled) {
                    return;
                }
                sAttempt++;
                install(guestApplication);
            }
        }, RETRY_DELAY_MS);
    }
}
