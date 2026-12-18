package xin.micro.blackbox.client.utils;

import android.os.Build;
import android.util.Log;

import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import java.util.Collections;
import java.util.HashSet;
import java.util.Set;

/**
 * 修正虚拟进程里 Android 兼容性开关（App Compatibility Changes）所依据的目标 SDK。
 *
 * <p>宿主进程由系统按<strong>宿主自身</strong>的 targetSdkVersion 绑定，framework 在
 * {@code ActivityThread.handleBindApplication} 时会把宿主的“已禁用兼容性开关”列表安装进
 * {@code AppCompatCallbacks}（{@code android.compat.Compatibility#setBehaviorChangeDelegate}）。
 * 虚拟 app 虽然有自己的 targetSdkVersion，但 {@code Compatibility.isChangeEnabled(long)}
 * 读到的仍是宿主的目标 SDK，于是 targetSdk&lt;31 的老应用会被当成 targetSdk 34+ 处理：最典型的
 * 就是 {@code PendingIntent.checkPendingIntent} 直接抛出
 * “Targeting S+ (version 31 and above) requires that one of FLAG_IMMUTABLE or FLAG_MUTABLE …”。
 *
 * <p>这里在虚拟 app 绑定后（宿主的 delegate 已安装、guest 代码尚未执行时）用
 * {@code Compatibility.setBehaviorChangeDelegate} 包一层动态代理：对低版本 targetSdk 的虚拟
 * app 关闭那些本不该生效的开关。配合 {@code ActivityManagerStub.GetIntentSender} 在 binder
 * 边界补上的 {@code FLAG_IMMUTABLE}，老应用创建的 PendingIntent 依然合法。
 */
public final class AppCompatCompat {

    private static final String TAG = "AppCompatCompat";

    /**
     * {@code android.app.PendingIntent.PENDING_INTENT_EXPLICIT_MUTABILITY_REQUIRED}
     */
    private static final long PENDING_INTENT_EXPLICIT_MUTABILITY_REQUIRED = 160794467L;

    private static final Set<Long> disabledChanges = Collections.synchronizedSet(new HashSet<>());
    private static boolean installed;

    private AppCompatCompat() {
    }

    /**
     * 让兼容性开关按虚拟 app 自己的 targetSdkVersion 生效。
     *
     * @param targetSdkVersion 当前虚拟 app 的 targetSdkVersion
     */
    public static void applyForGuest(int targetSdkVersion) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) {
            return;
        }
        // 只有 targetSdk < S 的应用才需要“回到旧行为”；targetSdk >= S 时应用本应自己传
        // FLAG_IMMUTABLE/FLAG_MUTABLE，framework 的默认判断即正确。
        if (targetSdkVersion < Build.VERSION_CODES.S) {
            disabledChanges.add(PENDING_INTENT_EXPLICIT_MUTABILITY_REQUIRED);
        }
        if (disabledChanges.isEmpty()) {
            return;
        }
        install();
    }

    private static synchronized void install() {
        if (installed) {
            return;
        }
        try {
            Class<?> compatibility = Class.forName("android.compat.Compatibility");
            Class<?> delegateType =
                    Class.forName("android.compat.Compatibility$BehaviorChangeDelegate");
            Method getter = compatibility.getDeclaredMethod("getBehaviorChangeDelegate");
            final Object delegate = getter.invoke(null);
            Object wrapper = Proxy.newProxyInstance(delegateType.getClassLoader(),
                    new Class<?>[]{delegateType}, (proxy, method, args) -> {
                        if ("isChangeEnabled".equals(method.getName())
                                && args != null && args.length == 1
                                && args[0] instanceof Long
                                && disabledChanges.contains(args[0])) {
                            return false;
                        }
                        try {
                            return method.invoke(delegate, args);
                        } catch (InvocationTargetException e) {
                            throw e.getCause();
                        }
                    });
            Method setter =
                    compatibility.getDeclaredMethod("setBehaviorChangeDelegate", delegateType);
            setter.invoke(null, wrapper);
            installed = true;
            Log.i(TAG, "installed behavior-change delegate, disabled=" + disabledChanges);
        } catch (Throwable t) {
            // 某些 ROM 可能缺失该隐藏 API；此时退化为 framework 默认行为，不影响其它功能。
            Log.w(TAG, "cannot install behavior-change delegate", t);
        }
    }
}
