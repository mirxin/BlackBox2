package com.example.plugin;

import android.app.Application;
import android.util.Log;

import org.luckypray.dexkit.DexKitBridge;
import org.luckypray.dexkit.query.FindMethod;
import org.luckypray.dexkit.query.matchers.MethodMatcher;
import org.luckypray.dexkit.result.MethodData;
import org.luckypray.dexkit.result.MethodDataList;

import java.lang.reflect.Method;

import xin.micro.blackbox.dexkit.DexKitCompat;

/**
 * 用 box-native 里的 DexKit 在访客 APK 中定位目标方法。
 *
 * <p>插件的 {@code Class.forName("com.tencent.mobileqq.channel.ChannelManager")} 只能按
 * “字面类名 + 字面方法名”查找。QQ 一旦把类名混淆掉（R8/加固壳），这条路永远失败，
 * 日志里就是 {@code ClassNotFoundException}。
 *
 * <p>DexKit 直接解析访客 APK 的 dex，按包名、方法名、参数类型、字符串常量等特征做匹配，
 * 因此即使类名被混淆，只要特征还在就能定位。这里用它兜底查找
 * {@code sendMessage(String, byte[], long)}。
 */
public final class DexKitScanner {

    private static final String TAG = "DexKitScanner";

    /** 先限定在 QQ 自己的包里，避免匹配到无关的 sendMessage。 */
    private static final String TARGET_PACKAGE = "com.tencent.mobileqq";

    /** 已知的目标包名，用于在多个候选里优先选中。 */
    private static final String HINT_PACKAGE = "com.tencent.mobileqq.channel";

    private static final String TARGET_METHOD = "sendMessage";

    private static final Object BRIDGE_LOCK = new Object();

    /** 解析 APK 很贵，跨调用缓存一个 bridge；换 APK（多开/多进程）时才重建。 */
    private static DexKitBridge sBridge;
    private static String sBridgeApkPath;

    private DexKitScanner() {
    }

    /**
     * 在访客 APK 里查找 {@code sendMessage(String, byte[], long)}。
     *
     * <p>会解析访客 APK 的 dex，属于耗时操作，请在后台线程调用。
     *
     * @param guestApplication 访客进程的 Application
     * @return 找到的方法；DexKit 不可用、没匹配到，或调用方类加载器无法解析该签名时返回 null
     */
    public static Method findChannelSendMessage(Application guestApplication) {
        if (guestApplication == null) {
            return null;
        }
        final ClassLoader guestClassLoader = guestApplication.getClassLoader();
        try {
            DexKitBridge bridge = bridge(guestApplication);

            MethodDataList candidates = bridge.findMethod(FindMethod.create()
                    .searchPackages(TARGET_PACKAGE)
                    .matcher(MethodMatcher.create()
                            .name(TARGET_METHOD)
                            .paramTypes(String.class, byte[].class, long.class)
                            .returnType("void")));

            Log.i(TAG, "DexKit matched " + candidates.size() + " candidate(s) for "
                    + TARGET_METHOD + "(String, byte[], long)");

            MethodData best = null;
            for (MethodData candidate : candidates) {
                String declaredClass = candidate.getDeclaredClassName();
                Log.i(TAG, "candidate: " + candidate.getMethodSign() + " @ " + declaredClass);
                if (best == null) {
                    best = candidate;
                }
                // 已知包名的候选优先；包名也被混淆时退回第一个。
                if (declaredClass != null && declaredClass.startsWith(HINT_PACKAGE)) {
                    best = candidate;
                    break;
                }
            }
            if (best == null) {
                return null;
            }

            Method target = best.getMethodInstance(guestClassLoader);
            Log.i(TAG, "resolved by DexKit: " + target);
            return target;
        } catch (Throwable error) {
            // DexKit 不可用（libdexkit.so 没打进宿主、ABI 不匹配等）或壳的 dex 无法解析，
            // 都不应该让插件崩溃，交给调用方走原有逻辑。
            Log.w(TAG, "DexKit lookup failed", error);
            return null;
        }
    }

    /** 释放缓存的 bridge；访客进程结束或插件停用时调用。 */
    public static void release() {
        synchronized (BRIDGE_LOCK) {
            DexKitCompat.closeQuietly(sBridge);
            sBridge = null;
            sBridgeApkPath = null;
        }
    }

    private static DexKitBridge bridge(Application guestApplication) {
        synchronized (BRIDGE_LOCK) {
            String apkPath = guestApplication.getApplicationInfo() != null
                    ? guestApplication.getApplicationInfo().sourceDir
                    : null;
            if (sBridge != null && sBridge.isValid()
                    && apkPath != null && apkPath.equals(sBridgeApkPath)) {
                return sBridge;
            }
            DexKitCompat.closeQuietly(sBridge);
            sBridge = DexKitCompat.createForApplication(guestApplication);
            sBridgeApkPath = apkPath;
            return sBridge;
        }
    }
}
