package xin.micro.blackbox.client.hook.proxies.pm;

import android.content.Intent;
import android.util.Log;

import java.lang.reflect.Method;
import java.lang.reflect.ParameterizedType;
import java.lang.reflect.Type;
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
 * <p>策略：虚拟包 → 读接口回答「空 / 合理的数值」，写接口回答成功但<b>不</b>改包名；宿主/系统包
 * → 完全交给真实服务，不拦截。</p>
 *
 * <h3>为什么必须按「接口实际签名」决定怎么交付返回值</h3>
 *
 * <p>{@code IShortcutService} 的返回值形态在各 Android 版本之间来回改过，<b>不能按某一版本写死</b>
 * （AOSP android8 ~ android17 逐版本核对）：</p>
 *
 * <pre>
 * 方法                              8 ~ 11               12                 13 ~ 15                        16+
 * getShortcuts / getShareTargets    ParceledListSlice    AndroidFuture      ParceledListSlice              ParceledListSlice
 * set/add/updateShortcuts           boolean              AndroidFuture      boolean                        boolean
 * requestPinShortcut                boolean              AndroidFuture      void + 末参 AndroidFuture&lt;String&gt;  boolean
 * createShortcutResultIntent        Intent               AndroidFuture      void + 末参 AndroidFuture&lt;Intent&gt;  Intent
 * pushDynamicShortcut/report*       void                 AndroidFuture      void                           void
 * </pre>
 *
 * <p>三种交付方式由 {@link #modeOf(Method)} 在注册期按反射签名判定：</p>
 * <ul>
 *   <li><b>DIRECT</b>：方法声明返回的就是值本身（boolean / Intent / ParceledListSlice / void）；</li>
 *   <li><b>FUTURE_RETURN</b>：方法声明返回 {@code AndroidFuture}（Android 12），值要包进
 *       {@code AndroidFuture.completedFuture(value)}；</li>
 *   <li><b>FUTURE_PARAM</b>：方法声明返回 {@code void} 且<b>最后一个参数</b>是
 *       {@code AndroidFuture}（Android 13 ~ 15），值要回填进那个参数 —— 解码出来的 future 带着
 *       调用方的 {@code IAndroidFuture} 回调 binder，调 {@code complete(value)} 就会把结果送回
 *       客户端，方法本身返回 void。</li>
 * </ul>
 *
 * <p><b>踩过的坑（Android 16 QPR2，访客启动崩在 BaseParceledListSlice.readCreator）</b>：以前不管
 * 签名，一律把返回值包进 {@code AndroidFuture}。在 16 上 {@code getShortcuts} 的声明返回类型是
 * {@code ParceledListSlice}，codec 按声明类型把 {@code AndroidFuture} 当切片写进 reply —— 客户端
 * 读到的列表长度是 {@code AndroidFuture} 的 done 标志（1），接着读到的「元素类名」是 failed 标志
 * （0），{@code readString16} 返回 null → {@code readParcelableCreator} 返回 null →
 * {@code creator.createFromParcel} 处 NPE。13 ~ 15 上 {@code getShortcuts} 同样直接返回切片，
 * {@code requestPinShortcut}/{@code createShortcutResultIntent} 则是 void + 末参 future，旧写法
 * 在这几个版本上也全错。</p>
 */
public final class ShortcutManagerStub {
    private static final String TAG = "ShortcutManagerStub";
    /** AIDL 的 {@code DESCRIPTOR}。 */
    private static final String DESCRIPTOR = "android.content.pm.IShortcutService";
    /** ServiceManager 里的名字（{@code Context.SHORTCUT_SERVICE}）。 */
    private static final String SERVICE = "shortcut";
    /** {@code AndroidFuture} 的类名（@hide，不能编译期引用）。 */
    private static final String FUTURE_CLASS = "com.android.internal.infra.AndroidFuture";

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
            hooks.put("getShortcuts", new EmptySliceIfVirtualHook(interfaceClass, "getShortcuts"));
            hooks.put("getShareTargets", new EmptySliceIfVirtualHook(interfaceClass, "getShareTargets"));
            hooks.put("hasShareTargets",
                    new ValueIfVirtualHook(interfaceClass, "hasShareTargets", Boolean.FALSE));
            // 配额类：给一个不会触发客户端「超出配额」分支的数值。
            hooks.put("getMaxShortcutCountPerActivity", new ValueIfVirtualHook(
                    interfaceClass, "getMaxShortcutCountPerActivity", 15));
            hooks.put("getRemainingCallCount", new ValueIfVirtualHook(
                    interfaceClass, "getRemainingCallCount", Integer.MAX_VALUE));
            hooks.put("getRateLimitResetTime", new ValueIfVirtualHook(
                    interfaceClass, "getRateLimitResetTime", 0L));
            hooks.put("getIconMaxDimensions", new ValueIfVirtualHook(
                    interfaceClass, "getIconMaxDimensions", 96));
            hooks.put("isRequestPinItemSupported", new ValueIfVirtualHook(
                    interfaceClass, "isRequestPinItemSupported", Boolean.TRUE));
            // 写接口：假装成功（系统里本来就没有虚拟包的快捷方式可写），并且不改包名。
            hooks.put("requestPinShortcut", new ValueIfVirtualHook(
                    interfaceClass, "requestPinShortcut", Boolean.TRUE));
            hooks.put("setDynamicShortcuts", new ValueIfVirtualHook(
                    interfaceClass, "setDynamicShortcuts", Boolean.TRUE));
            hooks.put("addDynamicShortcuts", new ValueIfVirtualHook(
                    interfaceClass, "addDynamicShortcuts", Boolean.TRUE));
            hooks.put("updateShortcuts", new ValueIfVirtualHook(
                    interfaceClass, "updateShortcuts", Boolean.TRUE));
            hooks.put("pushDynamicShortcut", new ValueIfVirtualHook(
                    interfaceClass, "pushDynamicShortcut", null));
            hooks.put("reportShortcutUsed", new ValueIfVirtualHook(
                    interfaceClass, "reportShortcutUsed", null));
            hooks.put("removeDynamicShortcuts", new ValueIfVirtualHook(
                    interfaceClass, "removeDynamicShortcuts", null));
            hooks.put("removeAllDynamicShortcuts", new ValueIfVirtualHook(
                    interfaceClass, "removeAllDynamicShortcuts", null));
            hooks.put("disableShortcuts", new ValueIfVirtualHook(
                    interfaceClass, "disableShortcuts", null));
            hooks.put("enableShortcuts", new ValueIfVirtualHook(
                    interfaceClass, "enableShortcuts", null));
            // createShortcutResultIntent：虚拟包返回带最小 extra 的空 Intent（形状正确、内容为空）。
            hooks.put("createShortcutResultIntent",
                    new CreateShortcutResultIntentHook(interfaceClass));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register shortcut hooks", t);
        }
    }

    // ---------------------------------------------------------------- 返回值交付方式

    private enum Mode {
        /** 方法直接返回这个值（含 void 与 null）。 */
        DIRECT,
        /** 方法返回 AndroidFuture：值要包进已完成的 future。 */
        FUTURE_RETURN,
        /** 方法返回 void 且末参是 AndroidFuture：值要回填进那个 future 参数。 */
        FUTURE_PARAM
    }

    /** 按方法<b>实际</b>的反射签名决定交付方式。 */
    private static Mode modeOf(Method method) {
        final Class<?> returnType = method.getReturnType();
        if (isFutureType(returnType)) {
            return Mode.FUTURE_RETURN;
        }
        final Class<?>[] params = method.getParameterTypes();
        if (returnType == void.class && params.length > 0
                && isFutureType(params[params.length - 1])) {
            return Mode.FUTURE_PARAM;
        }
        return Mode.DIRECT;
    }

    private static boolean isFutureType(Class<?> type) {
        return type != null && FUTURE_CLASS.equals(type.getName());
    }

    /** {@code AndroidFuture} 反射入口（@hide，不在 android.jar 里），解析一次缓存。 */
    private static final class FutureApi {
        static final Class<?> TYPE;
        static final Method COMPLETED_FUTURE;
        static final Method COMPLETE;

        static {
            Class<?> type = null;
            Method completedFuture = null;
            Method complete = null;
            try {
                type = Class.forName(FUTURE_CLASS);
                completedFuture = type.getMethod("completedFuture", Object.class);
                complete = type.getMethod("complete", Object.class);
            } catch (Throwable t) {
                Log.w(TAG, "AndroidFuture unavailable on this platform", t);
                type = null;
                completedFuture = null;
                complete = null;
            }
            TYPE = type;
            COMPLETED_FUTURE = completedFuture;
            COMPLETE = complete;
        }

        private FutureApi() {
        }
    }

    /**
     * 把值包进一个<b>已完成</b>的 {@code AndroidFuture}。
     *
     * <p>只在 {@link Mode#FUTURE_RETURN} 下调用（方法声明返回 {@code AndroidFuture} 时该类必然存在）。
     * 失败时抛异常让 dispatch 按 AIDL 约定写回错误，绝不返回原始值 —— 返回原始值会被 codec 按
     * {@code AndroidFuture} 类型写入，客户端读到的就是垃圾。</p>
     */
    private static Object futureOf(Object value) {
        if (FutureApi.TYPE != null) {
            try {
                if (FutureApi.COMPLETED_FUTURE != null) {
                    final Object future = FutureApi.COMPLETED_FUTURE.invoke(null, value);
                    if (future != null) {
                        return future;
                    }
                }
                final Object future = FutureApi.TYPE.getDeclaredConstructor().newInstance();
                FutureApi.COMPLETE.invoke(future, value);
                return future;
            } catch (Throwable t) {
                throw new IllegalStateException("cannot build AndroidFuture", t);
            }
        }
        throw new IllegalStateException("AndroidFuture is not available");
    }

    /**
     * 把值回填进末参 {@code AndroidFuture}（{@link Mode#FUTURE_PARAM}）。
     *
     * <p>这个 future 是从调用方传进来的参数解码出来的，带着调用方的 {@code IAndroidFuture} 回调
     * binder；调 {@code complete(value)} 就会把结果送回客户端。失败时抛异常：吞掉的话客户端
     * 的 {@code future.get()} 会永远挂住。</p>
     */
    private static void completeFuture(Object[] args, Object value) {
        final Object future = args != null && args.length > 0 ? args[args.length - 1] : null;
        if (future == null) {
            throw new IllegalStateException("missing AndroidFuture argument");
        }
        try {
            if (FutureApi.COMPLETE != null && FutureApi.TYPE != null
                    && FutureApi.TYPE.isInstance(future)) {
                FutureApi.COMPLETE.invoke(future, value);
                return;
            }
            final Method complete = future.getClass().getMethod("complete", Object.class);
            complete.setAccessible(true);
            complete.invoke(future, value);
        } catch (Throwable t) {
            throw new IllegalStateException("cannot complete AndroidFuture", t);
        }
    }

    // ---------------------------------------------------------------- 参数判断

    /**
     * 该方法的参数里是否有「装着」的虚拟包。
     *
     * <p>这个服务几乎所有接口的第一个参数都是 {@code callingPackage}（访客 Context 上
     * {@code getPackageName()} 仍是虚拟包名），真正的目标包名在第二个参数。所以判断要扫全部
     * String，而不是只看第一个。</p>
     *
     * <p>任何一步失败都返回 false（放行到真实服务）：判断本身不该成为崩溃源。</p>
     */
    private static boolean targetsVirtualPackage(Object[] args) {
        if (args == null) {
            return false;
        }
        try {
            final String host = xin.micro.blackbox.share.process.ProcessCore.getInstance()
                    .getHostPackageName();
            final int userId = BClient.getUserId();
            for (Object arg : args) {
                if (!(arg instanceof String)) {
                    continue;
                }
                final String value = (String) arg;
                if (value.isEmpty() || value.equals(host)) {
                    continue;
                }
                if (BPackageManager.get().isInstalled(value, userId)) {
                    return true;
                }
            }
        } catch (Throwable t) {
            Log.w(TAG, "cannot resolve package ownership, forward to the real service", t);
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

    // ---------------------------------------------------------------- hook

    /**
     * 所有 shortcut hook 的公共骨架：虚拟包 → 用 {@link #virtualValue} 算出的值按
     * {@link Mode} 交付；否则代问真实服务。
     *
     * <p>{@code returnsNullResult()} 恒为 true：{@code void} 方法、值为 null 的方法，以及
     * {@link Mode#FUTURE_PARAM}（回填 future 后返回 null）都必须截断，否则 dispatch 会把事务
     * 转发给真实服务，那里对虚拟包名会抛异常。</p>
     */
    abstract static class ShortcutHook extends BinderMethodHook {
        private final String name;
        private final Mode mode;
        /**
         * {@link Mode#FUTURE_PARAM} 且该 future 的泛型实参是 {@code String} 时，值要先转成
         * String 再 complete。典型：Android 13 ~ 15 的
         * {@code void requestPinShortcut(..., in AndroidFuture<String> ret)}，客户端是
         * {@code Boolean.parseBoolean(getFutureOrThrow(ret))} —— 若 complete 进去的是
         * Boolean，客户端 checkcast String 会抛 ClassCastException。
         */
        private final boolean futureParamIsString;

        ShortcutHook(Class<?> interfaceClass, String name) {
            this.name = name;
            Method method = null;
            try {
                method = interfaceClass.getMethod(name);
            } catch (NoSuchMethodException e) {
                Log.w(TAG, "no " + name + " on IShortcutService; hook will never match");
            }
            this.mode = method == null ? Mode.DIRECT : modeOf(method);
            this.futureParamIsString = method != null
                    && mode == Mode.FUTURE_PARAM && takesStringFuture(method);
        }

        /** 末参 future 的泛型实参是否为 {@code String}。 */
        private static boolean takesStringFuture(Method method) {
            final Type[] generics = method.getGenericParameterTypes();
            if (generics.length == 0) {
                return false;
            }
            final Type last = generics[generics.length - 1];
            if (!(last instanceof ParameterizedType)) {
                return false;
            }
            final Type[] arguments = ((ParameterizedType) last).getActualTypeArguments();
            return arguments.length == 1 && arguments[0] == String.class;
        }

        /** 虚拟包场景下要交付的值（boolean / Intent / ParceledListSlice / null）。 */
        protected abstract Object virtualValue(Object[] args);

        @Override
        protected Object beforeHook(Object[] args) {
            if (!targetsVirtualPackage(args)) {
                return callReal(name, args);
            }
            final Object value = virtualValue(args);
            switch (mode) {
                case FUTURE_RETURN:
                    return futureOf(value);
                case FUTURE_PARAM:
                    completeFuture(args, futureParamIsString && value != null
                            && !(value instanceof String) ? String.valueOf(value) : value);
                    return null;
                case DIRECT:
                default:
                    return value;
            }
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /** 虚拟包 → 返回空 {@code ParceledListSlice}；否则问真实服务。 */
    static final class EmptySliceIfVirtualHook extends ShortcutHook {
        EmptySliceIfVirtualHook(Class<?> interfaceClass, String name) {
            super(interfaceClass, name);
        }

        @Override
        protected Object virtualValue(Object[] args) {
            try {
                return ParceledListSliceCompat.create(Collections.emptyList());
            } catch (Throwable t) {
                throw new IllegalStateException("cannot build an empty ParceledListSlice", t);
            }
        }
    }

    /** 虚拟包 → 返回给定值；否则问真实服务。 */
    static final class ValueIfVirtualHook extends ShortcutHook {
        private final Object value;

        ValueIfVirtualHook(Class<?> interfaceClass, String name, Object value) {
            super(interfaceClass, name);
            this.value = value;
        }

        @Override
        protected Object virtualValue(Object[] args) {
            return value;
        }
    }

    /**
     * {@code createShortcutResultIntent}：虚拟包没有真实快捷方式，返回带最小 extra 的空
     * {@link Intent}；宿主/系统包问真实服务。
     */
    static final class CreateShortcutResultIntentHook extends ShortcutHook {
        CreateShortcutResultIntentHook(Class<?> interfaceClass) {
            super(interfaceClass, "createShortcutResultIntent");
        }

        @Override
        protected Object virtualValue(Object[] args) {
            final Intent intent = new Intent();
            // EXTRA_SHORTCUT_ID 是 createShortcutResultIntent 的约定字段；名字用字面量，
            // 避免碰到已废弃的 Intent.EXTRA_SHORTCUT_NAME。
            intent.putExtra(Intent.EXTRA_SHORTCUT_ID, "blackbox-virtual");
            intent.putExtra("android.intent.extra.shortcut.NAME", guestLabel());
            return intent;
        }
    }

    private static String guestLabel() {
        final String pkg = BClient.getVPackageName();
        return pkg != null ? pkg : "virtual";
    }
}
