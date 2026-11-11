package xin.micro.blackbox.client.hook.base;

import android.content.ComponentName;

import java.lang.reflect.Method;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.share.process.ProcessCore;

/**
 * Binder 级（{@link BinderMethodHook} 体系，服务于 {@code BinderInvocationStubX}）的
 * 包名/uid 改写 Hook 家族。
 *
 * <p>与 {@link ReplaceCallingPkgMethodHook} 等 {@code MethodHook} 版的区别：这里只看
 * 「已经解出来的 {@code Object[]}」，没有 {@code Method}，所以定位包名用的是
 * 「按类型 + 位置」的启发式（第一个 String / 最后一个 int / 第一个 ComponentName），
 * 语义与 {@link MethodParameterUtils} 里的同名方法一一对应。</p>
 *
 * <p>为什么 biner 级要单独一套：{@code BinderInvocationStubX} 的 hook 表和
 * {@code ClassInvocationStub} 的 {@code MethodHook} 表是两个独立容器，混用会在
 * {@code ClassCastException} 或「注册了但永远不命中」之间二选一。</p>
 */
public final class ReplaceBinderHooks {

    private ReplaceBinderHooks() {
    }

    /**
     * 把「第一个已安装的访客包名」换成宿主包名。
     *
     * <p>把 {@code callingPackage} 换成宿主是为了过系统的
     * {@code checkCallerIsSameApp(pkg)}；只换「确实装着」的包名，避免把
     * {@code action} / {@code permission} 这类同型 String 一起改掉。</p>
     */
    public static class ReplaceFirstPkg extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceFirstAppPkg(args);
            return null;
        }
    }

    /**
     * 「uid → 访客包名」的反向还原。
     *
     * <p>访客与宿主同 uid，真实 PMS 只知道 {@code 10205 → xin.micro.blackboxa64}。
     * QQ/MSF 收到 binder 调用后用 {@code Binder.getCallingUid()} 反查包名判断
     * 「是不是本应用发的」，查到宿主包名就判定非法并丢弃请求（日志
     * {@code MSF_Alive_Log found invalid uid call 10205}），SSO 全链路超时。
     * 这里对「本进程真实 uid / 本访客虚拟 uid」直接回答访客包名。</p>
     */
    public static class ReplaceUidWithGuestPkg extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length == 0 || !(args[0] instanceof Integer)) {
                return null;
            }
            int uid = (Integer) args[0];
            if (uid != android.os.Process.myUid() && uid != BClient.getVUid()
                    && uid != BClient.getUid()) {
                return null;
            }
            String guestPackage = BClient.getVPackageName();
            if (guestPackage == null) {
                return null;
            }
            return new String[]{guestPackage};
        }
    }

    /**
     * 把「恰好等于访客包名」的 String 参数换成宿主包名。
     *
     * <p>比 {@link ReplaceFirstPkg} 严格：只替换完全相等的项，不会误伤
     * {@code callingAttributionTag} / {@code featureId} 这类同型参数。</p>
     */
    public static class ReplaceGuestCallingPackage extends BinderMethodHook {

        /** 只扫描前 {@code limit} 个参数；{@code limit < 0} 表示全部。 */
        private final int mLimit;

        public ReplaceGuestCallingPackage() {
            this(-1);
        }

        public ReplaceGuestCallingPackage(int limit) {
            this.mLimit = limit;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null) {
                return null;
            }
            String guest = BClient.getVPackageName();
            String host = ProcessCore.getInstance().getHostPackageName();
            if (guest == null || host == null || guest.equals(host)) {
                return null;
            }
            int count = mLimit < 0 ? args.length : Math.min(mLimit, args.length);
            for (int i = 0; i < count; i++) {
                if (guest.equals(args[i])) {
                    args[i] = host;
                }
            }
            return null;
        }
    }

    /** 把参数里的 {@link ComponentName} 包名换成宿主包名（监听器/条件提供者查询类）。 */
    public static class ReplaceComponentPkg extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null) {
                return null;
            }
            String host = ProcessCore.getInstance().getHostPackageName();
            if (host == null) {
                return null;
            }
            for (int i = 0; i < args.length; i++) {
                if (args[i] instanceof ComponentName) {
                    ComponentName component = (ComponentName) args[i];
                    args[i] = new ComponentName(host, component.getClassName());
                }
            }
            return null;
        }
    }

    /**
     * ComponentName / String 双形态的「访客包名 → 宿主包名」。
     *
     * <p>用于 {@code getComponentEnabledSetting} / {@code setComponentEnabledSetting}
     * 这类既能收组件又能收包名、且不接受虚拟包名的接口。</p>
     */
    public static class ReplaceComponentOrPkg extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null) {
                return null;
            }
            String host = ProcessCore.getInstance().getHostPackageName();
            String guest = BClient.getVPackageName();
            if (host == null) {
                return null;
            }
            for (int i = 0; i < args.length; i++) {
                if (args[i] instanceof ComponentName) {
                    ComponentName component = (ComponentName) args[i];
                    args[i] = new ComponentName(host, component.getClassName());
                } else if (guest != null && guest.equals(args[i])) {
                    args[i] = host;
                }
            }
            return null;
        }
    }

    /**
     * 把「最后出现的 int 参数」（通常是 {@code userId}）收敛成宿主用户。
     *
     * <p>访客传 {@code user 1} 时框架会以
     * {@code Permission Denial: ... asks to run as user 1 but is calling from uid u0a205}
     * 拒绝整个调用；虚拟化里的访客本来就不该有能力跨用户。</p>
     */
    public static class ReplaceLastUserId extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceBroadcastUserId(args);
            return null;
        }
    }

    /** 固定返回值：只在 {@code BPackageManager} 认为该包「是本环境装着的」时截断。 */
    public static class FixedIfInstalled extends BinderMethodHook {
        private final Object mResult;
        private final boolean mInterceptNull;

        public FixedIfInstalled(Object result) {
            this(result, false);
        }

        public FixedIfInstalled(Object result, boolean interceptNull) {
            this.mResult = result;
            this.mInterceptNull = interceptNull;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            String pkg = firstString(args);
            if (pkg != null && BPackageManager.get().isInstalled(pkg, BClient.getUserId())) {
                return mResult;
            }
            return null;
        }

        @Override
        protected boolean returnsNullResult() {
            return mInterceptNull;
        }
    }

    /** 从参数里取第一个非空 String。 */
    public static String firstString(Object[] args) {
        if (args == null) {
            return null;
        }
        for (Object arg : args) {
            if (arg instanceof String && !((String) arg).isEmpty()) {
                return (String) arg;
            }
        }
        return null;
    }

    /** 从参数里取第一个 {@link ComponentName}。 */
    public static ComponentName firstComponent(Object[] args) {
        if (args == null) {
            return null;
        }
        for (Object arg : args) {
            if (arg instanceof ComponentName) {
                return (ComponentName) arg;
            }
        }
        return null;
    }

    /** 判断 {@code method} 的返回类型是不是 {@code boolean}/{@code Boolean}。 */
    public static boolean returnsBoolean(Method method) {
        if (method == null) {
            return false;
        }
        Class<?> type = method.getReturnType();
        return type == boolean.class || type == Boolean.class;
    }
}
