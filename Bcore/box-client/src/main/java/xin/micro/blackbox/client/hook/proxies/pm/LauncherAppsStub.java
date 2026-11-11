package xin.micro.blackbox.client.hook.proxies.pm;

import android.content.ComponentName;
import android.content.Context;
import android.content.pm.ActivityInfo;
import android.content.pm.ResolveInfo;
import android.os.Build;
import android.os.IBinder;

import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

import mirror.android.content.pm.ILauncherApps;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.MethodHook;
import xin.micro.blackbox.client.hook.base.ResultStaticMethodHook;
import xin.micro.blackbox.client.hook.base.StaticMethodHook;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.compat.ParceledListSliceCompat;

/**
 * {@code ILauncherApps} 代理 —— 桌面（Launcher）看到的「已安装应用」入口。
 *
 * <p>之前的实现只有一个 {@code onBindMethod()} 空体和一句
 * {@code replaceFirstAppPkg(args)}（还只作用于第一个参数），等于<b>一个 hook 都没有</b>。
 * 后果是：只要访客进程里跑的是桌面 / 应用抽屉，{@code LauncherApps.getActivityList(...)}
 * 带着访客包名落到真实 {@code LauncherAppsService}，那边只认识宿主包名，于是</p>
 *
 * <ul>
 *   <li>{@code getLauncherActivities} 返回空 → 虚拟空间里的应用「一个都不显示」；</li>
 *   <li>{@code isPackageEnabled} / {@code isActivityEnabled} 恒 false → 图标被灰掉；</li>
 *   <li>{@code getApplicationInfo} 抛 {@code NameNotFoundException}。</li>
 * </ul>
 *
 * <p>现在把这几条都接回服务端包表，并对宿主/系统应用原样透传。</p>
 */
public class LauncherAppsStub extends BinderInvocationStub {

    private static final String TAG = "LauncherAppsStub";

    public LauncherAppsStub() {
        super(ServiceManager.getService.call(Context.LAUNCHER_APPS_SERVICE));
    }

    @Override
    protected Object getWho() {
        IBinder binder = ServiceManager.getService.call(Context.LAUNCHER_APPS_SERVICE);
        // 低版本 / 部分 ROM 上镜像类解析不到，直接 null.call() 会 NPE 并打断整轮注入。
        if (binder == null || ILauncherApps.Stub.asInterface == null) {
            return null;
        }
        return ILauncherApps.Stub.asInterface.call(binder);
    }

    @Override
    public boolean isBadEnv() {
        return ILauncherApps.Stub.TYPE == null || ILauncherApps.Stub.asInterface == null;
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.LAUNCHER_APPS_SERVICE);
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new GetLauncherActivitiesHook());
        addMethodHook(new ResolveLauncherActivityHook());
        // Android 11 及更早没有 resolveLauncherActivityInternal，等价接口是
        // resolveActivity(callingPackage, ComponentName, UserHandle) → ActivityInfo。
        addMethodHook(new ResolveActivityHook());
        addMethodHook(new IsPackageEnabledHook());
        addMethodHook(new IsActivityEnabledHook());
        addMethodHook(new GetApplicationInfoHook());
        // 建议栏（Android 11+）：虚拟应用不该出现在「猜你想用」里，也不该因为
        // 「真实 PMS 不认识这个包」而抛异常。
        addMethodHook(new ResultStaticMethodHook("shouldHideFromSuggestions", Boolean.TRUE));
    }

    @Override
    public Object invoke(Object proxy, Method method, Object[] args) throws Throwable {
        // 这里**故意不**统一改写包名。{@code ILauncherApps} 的签名基本都是
        // (callingPackage, 目标包名, ...)，而 {@code replaceFirstAppPkg} 会把第一个
        // 「装着」的 String 换成宿主包名 —— 那正好是目标包名，于是 hook 里再也认不出
        // 「这次问的是虚拟应用」，全部退化成转发给真实服务（问虚拟包必然没有结果）。
        // callingPackage 的改写下放到各 hook 的转发路径（{@link #forward}）。
        return super.invoke(proxy, method, args);
    }

    // ---------------------------------------------------------------- hooks

    /**
     * {@code getLauncherActivities(callingPackage, packageName, UserHandle)}。
     *
     * <p>切片元素类型在 S 前后<strong>不一样</strong>，这是本 hook 最容易写错的地方：</p>
     * <ul>
     *   <li>Android 11 及更早：{@code LauncherAppsService.getLauncherActivities} 返回
     *       {@code ParceledListSlice<ResolveInfo>}，直接把自己的 {@code ResolveInfo} 列表
     *       打包回去即可；</li>
     *   <li>Android 12 起：元素换成 @hide 的 {@code LauncherActivityInfoInternal}，构造器是
     *       {@code (ActivityInfo, IncrementalStatesInfo, UserHandle, boolean)}，只能反射构造。</li>
     * </ul>
     * <p>无论哪一支，构造不出来时都回<b>空切片</b>而不是 null —— 客户端拿到 null 会 NPE。</p>
     */
    static class GetLauncherActivitiesHook extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getLauncherActivities";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            String packageName = virtualTarget(args);
            if (packageName == null) {
                return forward(who, method, args);
            }
            List<ResolveInfo> activities = queryLauncherActivities(packageName);
            if (activities == null || activities.isEmpty()) {
                return ParceledListSliceCompat.create(Collections.emptyList());
            }
            if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) {
                // Android 11 及更早：切片元素就是 ResolveInfo
                // （LauncherAppsService.getLauncherActivities 返回 ParceledListSlice<ResolveInfo>），
                // 可以原样交给客户端。
                return ParceledListSliceCompat.create(new ArrayList<>(activities));
            }
            Object internal = buildLauncherActivityInfoList(activities);
            if (internal != null) {
                return internal;
            }
            // 隐藏类构造失败：回空切片比返回 null（客户端会 NPE）或让系统抛异常安全。
            return ParceledListSliceCompat.create(Collections.emptyList());
        }
    }

    /** {@code resolveLauncherActivityInternal(callingPackage, ComponentName, UserHandle)}。 */
    static class ResolveLauncherActivityHook extends MethodHook {
        @Override
        protected String getMethodName() {
            return "resolveLauncherActivityInternal";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            ComponentName component = firstComponent(args);
            if (component == null || !isVirtualPackage(component.getPackageName())) {
                return forward(who, method, args);
            }
            ActivityInfo info = BPackageManager.get().getActivityInfo(component, 0,
                    BClient.getUserId());
            if (info == null) {
                return null;
            }
            ResolveInfo resolveInfo = new ResolveInfo();
            resolveInfo.activityInfo = info;
            Object internal = buildLauncherActivityInfoList(
                    Collections.singletonList(resolveInfo));
            return internal != null ? firstOf(internal) : null;
        }
    }

    /** {@code resolveActivity(callingPackage, ComponentName, UserHandle)}（Android 11-）。 */
    static class ResolveActivityHook extends MethodHook {
        @Override
        protected String getMethodName() {
            return "resolveActivity";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            ComponentName component = firstComponent(args);
            if (component == null || !isVirtualPackage(component.getPackageName())) {
                return forward(who, method, args);
            }
            return BPackageManager.get().getActivityInfo(component, 0, BClient.getUserId());
        }
    }

    /** {@code isPackageEnabled(callingPackage, packageName, UserHandle)}。 */
    static class IsPackageEnabledHook extends StaticMethodHook {
        IsPackageEnabledHook() {
            super("isPackageEnabled");
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (virtualTarget(args) != null) {
                return Boolean.TRUE;
            }
            return forward(who, method, args);
        }
    }

    /** {@code isActivityEnabled(callingPackage, ComponentName, UserHandle)}。 */
    static class IsActivityEnabledHook extends StaticMethodHook {
        IsActivityEnabledHook() {
            super("isActivityEnabled");
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            ComponentName component = firstComponent(args);
            if (component != null && isVirtualPackage(component.getPackageName())) {
                // 服务端包表里能查到具体 Activity 才算启用。
                return BPackageManager.get().getActivityInfo(component, 0,
                        BClient.getUserId()) != null;
            }
            return forward(who, method, args);
        }
    }

    /** {@code getApplicationInfo(callingPackage, packageName, flags, UserHandle)}。 */
    static class GetApplicationInfoHook extends StaticMethodHook {
        GetApplicationInfoHook() {
            super("getApplicationInfo");
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            String packageName = virtualTarget(args);
            if (packageName != null) {
                int flags = flagsIndex(args);
                return BPackageManager.get().getApplicationInfo(packageName, flags,
                        BClient.getUserId());
            }
            return forward(who, method, args);
        }
    }

    // ---------------------------------------------------------------- 辅助

    private static boolean isVirtualPackage(String packageName) {
        return packageName != null
                && BPackageManager.get().isInstalled(packageName, BClient.getUserId());
    }

    /** 服务端查询「这个包所有带 LAUNCHER 类别的 Activity」。 */
    private static List<ResolveInfo> queryLauncherActivities(String packageName) {
        android.content.Intent intent = new android.content.Intent(
                android.content.Intent.ACTION_MAIN);
        intent.addCategory(android.content.Intent.CATEGORY_LAUNCHER);
        intent.setPackage(packageName);
        return BPackageManager.get().queryIntentActivities(intent, 0, null, BClient.getUserId());
    }

    /**
     * 把 {@link ResolveInfo} 列表转成 {@code ParceledListSlice<LauncherActivityInfoInternal>}。
     *
     * <p>这两个都是 @hide，只能反射；构造签名在不同版本上变过（Android 12 起多了
     * {@code IncrementalStatesInfo} 与 {@code supportsMultiInstance}），逐版本试。</p>
     */
    private static Object buildLauncherActivityInfoList(List<ResolveInfo> activities) {
        try {
            Class<?> internalClass = Class.forName(
                    "android.content.pm.LauncherActivityInfoInternal");
            Class<?> incrementalClass = Class.forName(
                    "android.content.pm.IncrementalStatesInfo");
            android.os.UserHandle user = android.os.Process.myUserHandle();
            List<Object> list = new ArrayList<>(activities.size());
            for (ResolveInfo resolveInfo : activities) {
                ActivityInfo info = resolveInfo.activityInfo;
                if (info == null) {
                    continue;
                }
                Object internal = newLauncherActivityInfo(internalClass, incrementalClass, info,
                        user);
                if (internal != null) {
                    list.add(internal);
                }
            }
            if (list.isEmpty()) {
                return null;
            }
            return ParceledListSliceCompat.create(list);
        } catch (Throwable t) {
            return null;
        }
    }

    private static Object newLauncherActivityInfo(Class<?> internalClass, Class<?> incrementalClass,
                                                  ActivityInfo info, android.os.UserHandle user) {
        // Android 12+： (ActivityInfo, IncrementalStatesInfo, UserHandle, boolean)
        try {
            Object incremental = incrementalClass.getConstructor(int.class).newInstance(0);
            return internalClass.getConstructor(ActivityInfo.class, incrementalClass,
                    android.os.UserHandle.class, boolean.class)
                    .newInstance(info, incremental, user, false);
        } catch (Throwable ignored) {
            // 继续试老签名
        }
        // Android 10~11： (ActivityInfo, UserHandle)
        try {
            return internalClass.getConstructor(ActivityInfo.class, android.os.UserHandle.class)
                    .newInstance(info, user);
        } catch (Throwable ignored) {
            // 继续试老签名
        }
        // Android 8~9： (ActivityInfo, UserHandle, boolean)
        try {
            return internalClass.getConstructor(ActivityInfo.class, android.os.UserHandle.class,
                    boolean.class).newInstance(info, user, false);
        } catch (Throwable ignored) {
            return null;
        }
    }

    private static Object firstOf(Object slice) {
        List<?> list = ParceledListSliceCompat.getList(slice);
        return list == null || list.isEmpty() ? null : list.get(0);
    }

    /**
     * 参数里的「目标包名」：跳过第 0 个（{@code callingPackage}），返回第一个
     * 装着虚拟包的 String；都不是则返回 {@code null}。
     *
     * <p>不用「第 2 个 String」这种位置假设：{@code ILauncherApps} 各版本签名虽都以
     * {@code callingPackage} 开头，但目标包名的位置并不固定（有的方法叫
     * {@code packageName}，有的是 {@code ComponentName} 的一部分）。直接问「哪个是虚拟包」
     * 既准确又不会误伤系统包。</p>
     */
    private static String virtualTarget(Object[] args) {
        if (args == null) {
            return null;
        }
        for (int i = 1; i < args.length; i++) {
            if (!(args[i] instanceof String)) {
                continue;
            }
            String value = (String) args[i];
            if (isVirtualPackage(value)) {
                return value;
            }
        }
        return null;
    }

    /**
     * 交给真实服务之前改写 {@code callingPackage}。
     *
     * <p>{@code LauncherAppsService} 会用 {@code callingPackage} 做
     * {@code checkCallerIsSameApp}（包名 ↔ uid 必须对上）。访客传的是自己的包名、
     * 而 uid 是宿主 uid，不改写就是
     * {@code SecurityException: Package <guest> does not belong to uid <host>}。</p>
     */
    private static Object forward(Object who, Method method, Object[] args) throws Throwable {
        rewriteCallingPackage(args);
        return method.invoke(who, args);
    }

    private static void rewriteCallingPackage(Object[] args) {
        if (args == null || args.length == 0 || !(args[0] instanceof String)) {
            return;
        }
        String host = ProcessCore.getInstance().getHostPackageName();
        String calling = (String) args[0];
        if (!host.equals(calling) && isVirtualPackage(calling)) {
            args[0] = host;
        }
    }

    private static ComponentName firstComponent(Object[] args) {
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

    /** 参数里的 flags（int）——{@code getApplicationInfo} 的签名里它在包名之后。 */
    private static int flagsIndex(Object[] args) {
        if (args == null) {
            return 0;
        }
        for (Object arg : args) {
            if (arg instanceof Integer) {
                return (Integer) arg;
            }
        }
        return 0;
    }
}
