package xin.micro.blackbox.client.hook.proxies.appwidget;

import android.os.Bundle;
import android.util.Log;

import java.lang.reflect.Method;
import java.util.Collections;
import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.utils.compat.ParceledListSliceCompat;

/**
 * {@code com.android.internal.appwidget.IAppWidgetService}（{@code ServiceManager} 名
 * {@code appwidget}）的 hook，走 native binder 拦截。
 *
 * <h3>策略（沿用旧实现）</h3>
 * <p>访客进程不参与系统的 widget 宿主体系：桌面 / 通知栏小工具的真实状态一律不暴露，
 * 绝大多数接口直接截断成「空结果」；只有少数真正要落地的入口才带着改写后的包名问真实服务。</p>
 *
 * <h3>{@code invoke()} 里的全接口预改写怎么迁（契约 §6.2）</h3>
 * <p>旧实现在 {@code invoke()} 里对<b>每一个</b>方法先
 * {@code MethodParameterUtils.replaceAllAppPkg(args)} 再转发。新模型下没有「全接口默认 hook」，
 * 而且改 {@code args} 对 native 的转发本来就没有效果（转发送出的是调用方的原始 {@code Parcel}）。
 * 所以按方法逐个处理：</p>
 * <ul>
 *   <li><b>截断型</b>的方法不需要改写 —— 它们根本不会走到真实服务，改写参数毫无意义；
 *       也就是说旧实现那一步对它们本来就是空转。</li>
 *   <li><b>旧实现里没登记、直接落到真实服务</b>的方法（{@code requestPinAppWidget} /
 *       {@code updateAppWidgetProviderInfo} / {@code noteAppWidgetTapped}）登记一条
 *       {@link ReplaceAllPkgHook}：改写后自己问一次真实服务（契约 §6.2 要求逐个列出，
 *       不发明「全接口默认 hook」）。</li>
 * </ul>
 *
 * <h3>为什么截断值按<b>声明返回类型</b>现算</h3>
 * <p>{@code IAppWidgetService} 的返回类型在版本间变过好几次：{@code startListening} 在旧版本
 * 是 {@code int[]}、新版本是 {@code ParceledListSlice}；{@code getNotificationChannelGroups}
 * 一类的方法也换过形态。写死一个值会在某一端被客户端强转失败，所以这里在<b>注册期</b>反射
 * 取到的 {@link Method} 上读声明返回类型，构造对应的截断值。</p>
 */
public final class AppWidgetManagerStub {

    private static final String TAG = "AppWidgetManagerStub";

    /** AIDL 的 {@code DESCRIPTOR}，见 {@code com/android/internal/appwidget/IAppWidgetService.aidl}。 */
    private static final String DESCRIPTOR = "com.android.internal.appwidget.IAppWidgetService";
    /** {@code Context.APPWIDGET_SERVICE}。 */
    private static final String SERVICE = "appwidget";

    private AppWidgetManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; appwidget hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            bindTruncatedHooks(hooks, interfaceClass);
            bindRewriteHooks(hooks, interfaceClass);

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register appwidget hooks", t);
        }
    }

    // ---------------------------------------------------------------- 登记

    /**
     * 截断型方法清单（沿用旧 {@code onBindMethod()} 的名字集合）。
     *
     * <p>截断值不写死，按声明返回类型现算（见 {@link TruncatedHook}）。</p>
     */
    private static final String[] TRUNCATED = {
            // for AppWidgetHost
            "startListening",
            "stopListening",
            "allocateAppWidgetId",
            "deleteAppWidgetId",
            "deleteHost",
            "deleteAllHosts",
            "getAppWidgetViews",
            "getAppWidgetIdsForHost",
            "createAppWidgetConfigIntentSender",
            // for AppWidgetManager
            "updateAppWidgetIds",
            "updateAppWidgetOptions",
            "getAppWidgetOptions",
            "partiallyUpdateAppWidgetIds",
            "updateAppWidgetProvider",
            "notifyAppWidgetViewDataChanged",
            "getInstalledProvidersForProfile",
            "getAppWidgetInfo",
            "hasBindAppWidgetPermission",
            "setBindAppWidgetPermission",
            "bindAppWidgetId",
            "bindRemoteViewsService",
            // 已被 AOSP 从 IAppWidgetService.aidl 移除，但仍存在于不少在售 ROM 上：
            // 按运行期探测决定要不要登记，不能硬塞（否则 hooks 里会有一条永远不命中的规则）。
            "unbindRemoteViewsService",
            "getAppWidgetIds",
            "isBoundWidgetPackage",
    };

    private static void bindTruncatedHooks(Map<String, BinderMethodHook> hooks,
                                          Class<?> interfaceClass) {
        for (String name : TRUNCATED) {
            final Method method = find(interfaceClass, name);
            if (method == null) {
                Log.i(TAG, DESCRIPTOR + " has no " + name + " on this ROM, skip");
                continue;
            }
            hooks.put(name, new TruncatedHook(method));
        }
    }

    /**
     * 旧实现里没登记 hook、因而带着 {@code replaceAllAppPkg} 落到真实服务的那几个入口。
     */
    private static void bindRewriteHooks(Map<String, BinderMethodHook> hooks,
                                         Class<?> interfaceClass) {
        // boolean requestPinAppWidget(String packageName, ComponentName, Bundle, IntentSender)
        addRewriteHook(hooks, interfaceClass, "requestPinAppWidget");
        // void updateAppWidgetProviderInfo(ComponentName provider, String metadataKey)
        addRewriteHook(hooks, interfaceClass, "updateAppWidgetProviderInfo");
        // oneway void noteAppWidgetTapped(String callingPackage, int appWidgetId)
        addRewriteHook(hooks, interfaceClass, "noteAppWidgetTapped");
        // isRequestPinAppWidgetSupported() 无参数：replaceAllAppPkg 对它本来就是空转，
        // 因此不需要登记 —— native 的 NOT_HANDLED 会把事务原样转发，语义完全一致。
    }

    private static void addRewriteHook(Map<String, BinderMethodHook> hooks, Class<?> interfaceClass,
                                       String name) {
        final Method method = find(interfaceClass, name);
        if (method == null) {
            Log.i(TAG, DESCRIPTOR + " has no " + name + " on this ROM, skip");
            return;
        }
        hooks.put(name, new ReplaceAllPkgHook(name, method.getReturnType()));
    }

    private static Method find(Class<?> interfaceClass, String name) {
        for (Method method : interfaceClass.getMethods()) {
            if (method.getName().equals(name)) {
                return method;
            }
        }
        return null;
    }

    // ---------------------------------------------------------------- hook 实现

    /**
     * 按被 hook 方法的<b>声明返回类型</b>给出截断值。
     *
     * <p>{@code void} 与引用类型都必须声明 {@link #returnsNullResult()}：否则
     * {@code dispatch} 会把 null 判成「不拦截」，把事务转发给真实服务 —— 那里对访客包名会抛
     * {@code SecurityException}（widget 归属校验 {@code checkCallerIsSameApp}）。</p>
     */
    static final class TruncatedHook extends BinderMethodHook {

        private final boolean slice;
        private final Object value;

        TruncatedHook(Method method) {
            this.slice = ParceledListSliceCompat.isReturnParceledListSlice(method);
            this.value = slice ? null : defaultValue(method.getReturnType());
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (!slice) {
                return value;
            }
            // 空切片<b>每次调用现造</b>：{@link ParceledListSliceCompat#create} 在构造器解析
            // 不到的老 ROM 上会抛异常，而 hook 实例是注册期一次性建好的 —— 那时一抛会把整张
            // 表带走。现造失败返回 null（配合同样为 true 的 returnsNullResult()），
            // 甲方拿到的是「空列表」而不是崩溃。
            try {
                return ParceledListSliceCompat.create(Collections.emptyList());
            } catch (Throwable t) {
                Log.w(TAG, "cannot build an empty ParceledListSlice, replying null", t);
                return null;
            }
        }

        @Override
        protected boolean returnsNullResult() {
            // void / 引用类型（含切片造不出来时的 null）都必须截断：返回 null 若不声明，
            // dispatch 会判成「不拦截」并把事务转发给真实服务，那里对访客包名会抛
            // SecurityException（checkCallerIsSameApp 的 widget 归属校验）。
            return true;
        }

        /**
         * 与 {@code AutoResultStaticMethodHook.getDefaultValue} 同语义，但对数组返回
         * <b>空数组</b>、对 {@code Bundle} 返回空 {@code Bundle} 而不是 null：
         * 调用方普遍直接遍历 / 读字段，null 会让它们 NPE。
         */
        private static Object defaultValue(Class<?> type) {
            if (type == void.class || type == String.class) {
                return null;
            }
            if (type == boolean.class) {
                return Boolean.FALSE;
            }
            if (type == int.class) {
                return 0;
            }
            if (type == long.class) {
                return 0L;
            }
            if (type == short.class) {
                return (short) 0;
            }
            if (type == byte.class) {
                return (byte) 0;
            }
            if (type == char.class) {
                return (char) 0;
            }
            if (type == float.class) {
                return 0f;
            }
            if (type == double.class) {
                return 0d;
            }
            if (type.isArray()) {
                // getAppWidgetIds / getAppWidgetIdsForHost（旧版本）都是 int[]。
                return java.lang.reflect.Array.newInstance(type.getComponentType(), 0);
            }
            if (type == Bundle.class) {
                return new Bundle();
            }
            // 其余引用类型（RemoteViews / IntentSender / AppWidgetProviderInfo）：
            // null 就是「正确答案」。
            return null;
        }
    }

    /**
     * {@code replaceAllAppPkg} + 自己问一次真实服务（旧 {@code invoke()} 里的那一步）。
     *
     * <p>不能像以前那样「改 {@code args} 然后放行」：native 转发送出的是调用方的原始
     * {@code Parcel}，这里的 {@code args} 只是解码出来的副本。所以由本 hook 带着改写后的参数
     * 自己调一次真实服务（靠 {@code binder_hook.c} 的同接口重入闸门避免递归）。</p>
     */
    static final class ReplaceAllPkgHook extends BinderMethodHook {

        private final String method;
        private final boolean voidMethod;

        ReplaceAllPkgHook(String method, Class<?> returnType) {
            this.method = method;
            this.voidMethod = returnType == void.class;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceAllAppPkg(args);
            return NativeCalls.callQuietly(SERVICE, method, args);
        }

        @Override
        protected boolean returnsNullResult() {
            // void 方法（updateAppWidgetProviderInfo / noteAppWidgetTapped）的真实调用没有
            // 返回值；不声明就会被判成「不拦截」，把<b>未改写</b>的原始参数转发出去。
            return voidMethod;
        }
    }
}
