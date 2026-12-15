package xin.micro.blackbox.client.hook.proxies.pm;

import android.content.Intent;
import android.util.Log;

import java.lang.reflect.Method;
import java.util.Collections;
import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.utils.compat.ParceledListSliceCompat;

/**
 * {@code IShortcutService}（快捷方式 / 固定到桌面），走 native binder 拦截。
 *
 * <p>旧实现的策略保留：虚拟包 → 读接口回答「空 / 合理的数值」，写接口回答 true 但<b>不</b>改
 * 包名；宿主/系统包 → 完全交给真实服务，不拦截。</p>
 *
 * <p><b>AOSP 16 / rec 的 {@code IShortcutService.aidl} 核对</b>：</p>
 * <ul>
 *   <li>旧代码的 {@code getShortcutConfigActivities}、{@code hasShortcutHostPermission}、
 *       {@code pinShortcuts} 在该 AIDL 里不存在，不能登记，已丢弃；</li>
 *   <li>大部分写接口（{@code setDynamicShortcuts}/{@code addDynamicShortcuts}/
 *       {@code updateShortcuts}/{@code requestPinShortcut}/{@code createShortcutResultIntent}/
 *       {@code reportShortcutUsed}/{@code remove*}/{@code disableShortcuts}/{@code enableShortcuts}/
 *       {@code pushDynamicShortcut}/{@code getShortcuts}/{@code getShareTargets}）的声明返回类型
 *       是 {@code com.android.internal.infra.AndroidFuture}（实现 {@code Parcelable}），所以截断
 *       值必须包进一个已完成的 future，否则客户端 {@code future.get()} 拿到 null；这里用反射
 *       调 {@code AndroidFuture.completedFuture(value)}（该 @hide 类不在 android.jar 里）。</li>
 * </ul>
 */
public final class ShortcutManagerStub {
    private static final String TAG = "ShortcutManagerStub";
    /** AIDL 的 {@code DESCRIPTOR}。 */
    private static final String DESCRIPTOR = "android.content.pm.IShortcutService";
    /** ServiceManager 里的名字（{@code Context.SHORTCUT_SERVICE}）。 */
    private static final String SERVICE = "shortcut";

    private ShortcutManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; shortcut hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            // 读接口：虚拟包没有任何持久化快捷方式，给「空」而不是让真实服务抛
            // NameNotFoundException / SecurityException。
            hooks.put("getShortcuts", new EmptySliceIfVirtualHook("getShortcuts"));
            hooks.put("getShareTargets", new EmptySliceIfVirtualHook("getShareTargets"));
            hooks.put("hasShareTargets", new ValueIfVirtualHook("hasShareTargets", Boolean.FALSE));
            // 配额类：给一个不会触发客户端「超出配额」分支的数值。
            hooks.put("getMaxShortcutCountPerActivity",
                    new ValueIfVirtualHook("getMaxShortcutCountPerActivity", 15));
            hooks.put("getRemainingCallCount",
                    new ValueIfVirtualHook("getRemainingCallCount", Integer.MAX_VALUE));
            hooks.put("getRateLimitResetTime",
                    new ValueIfVirtualHook("getRateLimitResetTime", 0L));
            hooks.put("getIconMaxDimensions",
                    new ValueIfVirtualHook("getIconMaxDimensions", 96));
            hooks.put("isRequestPinItemSupported",
                    new ValueIfVirtualHook("isRequestPinItemSupported", Boolean.TRUE));
            // 写接口：假装成功（系统里本来就没有虚拟包的快捷方式可写），并且不改包名。
            hooks.put("requestPinShortcut", new ValueIfVirtualHook(
                    "requestPinShortcut", futureOf(Boolean.TRUE)));
            hooks.put("setDynamicShortcuts", new ValueIfVirtualHook(
                    "setDynamicShortcuts", futureOf(Boolean.TRUE)));
            hooks.put("addDynamicShortcuts", new ValueIfVirtualHook(
                    "addDynamicShortcuts", futureOf(Boolean.TRUE)));
            hooks.put("updateShortcuts", new ValueIfVirtualHook(
                    "updateShortcuts", futureOf(Boolean.TRUE)));
            hooks.put("pushDynamicShortcut", new ValueIfVirtualHook(
                    "pushDynamicShortcut", futureOf(null)));
            hooks.put("reportShortcutUsed", new ValueIfVirtualHook(
                    "reportShortcutUsed", futureOf(null)));
            hooks.put("removeDynamicShortcuts", new ValueIfVirtualHook(
                    "removeDynamicShortcuts", futureOf(null)));
            hooks.put("removeAllDynamicShortcuts", new ValueIfVirtualHook(
                    "removeAllDynamicShortcuts", futureOf(null)));
            hooks.put("disableShortcuts", new ValueIfVirtualHook(
                    "disableShortcuts", futureOf(null)));
            hooks.put("enableShortcuts", new ValueIfVirtualHook(
                    "enableShortcuts", futureOf(null)));
            // createShortcutResultIntent：虚拟包返回带最小 extra 的空 Intent（形状正确、内容为空）。
            hooks.put("createShortcutResultIntent", new CreateShortcutResultIntentHook());
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register shortcut hooks", t);
        }
    }

    /**
     * 把值包进 {@code AndroidFuture.completedFuture(value)}；老 ROM 上没有 AndroidFuture（这些
     * 方法的声明返回类型也不是 future）时原样返回。
     */
    private static Object futureOf(Object value) {
        try {
            final Class<?> futureClass = Class.forName("com.android.internal.infra.AndroidFuture");
            final Method completedFuture = futureClass.getMethod("completedFuture", Object.class);
            return completedFuture.invoke(null, value);
        } catch (Throwable t) {
            return value;
        }
    }

    /**
     * 该方法的参数字符串里是否有「装着」的虚拟包。
     *
     * <p>这个服务几乎所有接口的第一个参数都是 {@code callingPackage}（被 {@code ContextFixer}
     * 改成了宿主包名），真正的目标包名在第二个参数。所以判断要扫全部 String，而不是只看第一个。</p>
     */
    private static boolean targetsVirtualPackage(Object[] args) {
        if (args == null) {
            return false;
        }
        String host = xin.micro.blackbox.share.process.ProcessCore.getInstance()
                .getHostPackageName();
        for (Object arg : args) {
            if (arg instanceof String) {
                String value = (String) arg;
                if (value.isEmpty() || value.equals(host)) {
                    continue;
                }
                if (BPackageManager.get().isInstalled(value, BClient.getUserId())) {
                    return true;
                }
            }
        }
        return false;
    }

    private static Object callReal(String method, Object[] args) {
        try {
            return NativeCalls.call(SERVICE, method, args);
        } catch (RuntimeException e) {
            throw e;
        } catch (Error e) {
            throw e;
        } catch (Throwable t) {
            throw new RuntimeException(t);
        }
    }

    /** 虚拟包 → 返回空 {@code ParceledListSlice}（包成 future）；否则问真实服务。 */
    static final class EmptySliceIfVirtualHook extends BinderMethodHook {
        private final String method;

        EmptySliceIfVirtualHook(String method) {
            this.method = method;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (targetsVirtualPackage(args)) {
                return futureOf(ParceledListSliceCompat.create(Collections.emptyList()));
            }
            return callReal(method, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /** 虚拟包 → 返回给定值；否则问真实服务。 */
    static final class ValueIfVirtualHook extends BinderMethodHook {
        private final String method;
        private final Object value;

        ValueIfVirtualHook(String method, Object value) {
            this.method = method;
            this.value = value;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (targetsVirtualPackage(args)) {
                return value;
            }
            return callReal(method, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /**
     * {@code createShortcutResultIntent}：虚拟包没有真实快捷方式，返回带最小 extra 的空
     * {@link Intent}（包成 future）；宿主/系统包问真实服务。
     */
    static final class CreateShortcutResultIntentHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (!targetsVirtualPackage(args)) {
                return callReal("createShortcutResultIntent", args);
            }
            final Intent intent = new Intent();
            // EXTRA_SHORTCUT_ID 是 createShortcutResultIntent 的唯一约定字段；名字用字面量，
            // 避免碰到已废弃的 Intent.EXTRA_SHORTCUT_NAME。
            intent.putExtra(Intent.EXTRA_SHORTCUT_ID, "blackbox-virtual");
            intent.putExtra("android.intent.extra.shortcut.NAME", guestLabel());
            return futureOf(intent);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    private static String guestLabel() {
        String pkg = BClient.getVPackageName();
        return pkg != null ? pkg : "virtual";
    }
}
