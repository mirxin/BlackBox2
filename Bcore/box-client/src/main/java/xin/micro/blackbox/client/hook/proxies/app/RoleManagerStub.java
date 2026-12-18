package xin.micro.blackbox.client.hook.proxies.app;

import android.util.Log;

import java.util.Collections;
import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.managers.BPackageManager;

/**
 * 角色管理服务（{@code IRoleManager}，Android 10+）的 hook，走 native binder 拦截。
 *
 * <p>{@code RoleManager} 是「默认浏览器 / 默认短信 / 默认桌面 / 默认数字助理」的官方入口，
 * 大量应用在启动时会调 {@code isRoleAvailable} / {@code isRoleHeld} /
 * {@code getRoleHolders}。这些接口的包名参数都是 {@code callingPackage} 语义：</p>
 *
 * <ul>
 *   <li>访客传自己的包名，{@code RoleManagerService} 用它做
 *       {@code checkCallerIsSameApp} 与权限判定，包名和宿主 uid 对不上 →
 *       {@code SecurityException: Package <guest> does not belong to uid <host>}；</li>
 *   <li>{@code isRoleHeld(role, packageName)} 里被问的包名也是访客自己的，真实服务只认识
 *       宿主包名，于是恒返回 false —— 访客「我是不是默认浏览器」永远答否。</li>
 * </ul>
 *
 * <p>处理方式不变：把「等于已安装访客包名」的 String 参数换成宿主包名。role 名也是 String，
 * 所以必须精确匹配「装着」的包名才替换（{@code replaceAllAppPkg} 那种无脑替换会把 role 名
 * 也改掉，导致真实服务返回「未知角色」）。</p>
 *
 * <h3>与旧实现的差异</h3>
 * <p>旧 {@code BinderInvocationStub} 里能「改 {@code args} 后 {@code method.invoke}」，native
 * 拦截下不行：未认领的事务由 native 用调用方的原始 {@code Parcel} 转发，解码出来的
 * {@code Object[]} 只是副本。所以这里改成「改写参数 → 自己问一次真实服务 → 把答案交回去」，
 * 靠 {@code binder_hook.c} 的同接口重入闸门避免递归。</p>
 */
public final class RoleManagerStub {

    public static final String TAG = "RoleManagerStub";

    /**
     * AIDL 的 {@code DESCRIPTOR}，见 {@code IRoleManager.aidl}（packages/modules/Permission）。
     */
    private static final String DESCRIPTOR = "android.app.role.IRoleManager";
    /**
     * {@code Context.ROLE_SERVICE}；低版本 android.jar 里没有这个常量，用字面量。
     */
    private static final String SERVICE = "role";

    private RoleManagerStub() {
    }

    /**
     * 所有带 {@code callingPackage} / 目标包名的角色接口。
     *
     * <p>逐条对照 {@code IRoleManager.aidl}。旧实现里另有
     * {@code getRoleHolders} / {@code getRoleHoldersForUser} / {@code getDefaultApplication} /
     * {@code setDefaultApplication} / {@code isRoleVisible} 五条 —— 它们是
     * {@code RoleManager} 的<b>公开 Java API 方法名</b>，不是 AIDL 事务名，移植到 binder
     * 代理上从来没有被命中过（死规则），这里不再登记。</p>
     */
    private static final String[] ROLE_CALLS = {
            "isRoleAvailable",
            "isRoleHeld",
            "getRoleHoldersAsUser",
            "addRoleHolderAsUser",
            "removeRoleHolderAsUser",
            "clearRoleHoldersAsUser",
    };

    /**
     * 声明为 {@code void} 的接口：真实调用没有返回值。
     */
    private static final String[] VOID_CALLS = {
            "addRoleHolderAsUser",
            "removeRoleHolderAsUser",
            "clearRoleHoldersAsUser",
    };

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            // Android 10 之前没有这个接口（{@code Class.forName} 直接失败），跳过即可。
            Log.i(TAG, DESCRIPTOR + " is absent on this ROM, skip");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            for (String name : ROLE_CALLS) {
                hooks.put(name, new ReplaceGuestPackageHook(name, isVoid(name)));
            }
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register role hooks", t);
        }
    }

    private static boolean isVoid(String method) {
        for (String candidate : VOID_CALLS) {
            if (candidate.equals(method)) {
                return true;
            }
        }
        return false;
    }

    /**
     * 把「等于已安装访客包名」的 String 参数换成宿主包名，再问真实服务。
     *
     * <p>真实调用失败时给一个类型正确的默认值（而不是 null）：返回 null 会被
     * {@code dispatch} 判成「不拦截」，于是带着访客包名的原始事务被转发出去，
     * 又回到 {@code SecurityException} 那条老路上。</p>
     */
    static final class ReplaceGuestPackageHook extends BinderMethodHook {

        private final String method;
        private final boolean voidMethod;

        ReplaceGuestPackageHook(String method, boolean voidMethod) {
            this.method = method;
            this.voidMethod = voidMethod;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            rewrite(args);
            try {
                return NativeCalls.call(SERVICE, method, args);
            } catch (Throwable t) {
                Log.w(TAG, "real call " + SERVICE + "/" + method + " failed", t);
                return voidMethod ? null : defaultValue();
            }
        }

        @Override
        protected boolean returnsNullResult() {
            // void 方法：真实调用的「没有返回值」必须算已处理。
            return voidMethod;
        }

        /**
         * {@code void} 以外的方法声明返回 boolean 或 List&lt;String&gt;。
         */
        private Object defaultValue() {
            // {@code getRoleHoldersAsUser} 声明 List<String>：给空列表，调用方拿去遍历不会 NPE。
            return "getRoleHoldersAsUser".equals(method) ? Collections.emptyList() : Boolean.FALSE;
        }

        private static void rewrite(Object[] args) {
            if (args == null) {
                return;
            }
            final String host = ClientCore.getInstance().getHostPackageName();
            if (host == null) {
                return;
            }
            for (int i = 0; i < args.length; i++) {
                if (!(args[i] instanceof String)) {
                    continue;
                }
                final String value = (String) args[i];
                if (value.equals(host)) {
                    continue;
                }
                if (BPackageManager.get().isInstalled(value, BClient.getUserId())) {
                    args[i] = host;
                }
            }
        }
    }
}
