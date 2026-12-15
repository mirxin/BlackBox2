package xin.micro.blackbox.client.hook.proxies.pm;

import android.content.ComponentName;
import android.content.pm.ActivityInfo;
import android.content.pm.ResolveInfo;
import android.os.Build;
import android.util.Log;

import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.compat.ParceledListSliceCompat;

/**
 * {@code ILauncherApps} 代理 —— 桌面（Launcher）看到的「已安装应用」入口，走 native binder 拦截。
 *
 * <p>之前的实现只有一个 {@code onBindMethod()} 空体和一句 {@code replaceFirstAppPkg(args)}，
 * 等于<b>一个 hook 都没有</b>。后果是：只要访客进程里跑的是桌面 / 应用抽屉，
 * {@code LauncherApps.getActivityList(...)} 带着访客包名落到真实 {@code LauncherAppsService}，
 * 那边只认识宿主包名，于是</p>
 *
 * <ul>
 *   <li>{@code getLauncherActivities} 返回空 → 虚拟空间里的应用「一个都不显示」；</li>
 *   <li>{@code isPackageEnabled} / {@code isActivityEnabled} 恒 false → 图标被灰掉；</li>
 *   <li>{@code getApplicationInfo} 抛 {@code NameNotFoundException}。</li>
 * </ul>
 *
 * <p>现在这几条都接回服务端包表，并对宿主 / 系统应用原样透传。</p>
 *
 * <h3>为什么<b>不</b>做「全接口 callingPackage 预改写」</h3>
 *
 * <p>{@code ILauncherApps} 的签名基本都是 {@code (callingPackage, 目标包名, UserHandle)}。
 * {@code replaceFirstAppPkg} 会把第一个「装着」的 String 换成宿主包名 —— 而那个位置在
 * {@code getLauncherActivities} / {@code isPackageEnabled} / {@code getApplicationInfo} 里正好是
 * <b>目标包名</b>，在 {@code isActivityEnabled} / {@code resolveLauncherActivityInternal} 里则是
 * {@code ComponentName} 里的包名。改写它会让 hook 再也认不出「这次问的是虚拟应用」，
 * 全部退化成转发给真实服务（问虚拟包必然没有结果）。</p>
 *
 * <p>所以 callingPackage 的改写下放到各 hook 自己的<b>转发路径</b>
 * （{@link #forward}）—— 只在那里、且只改第 0 位。这是旧实现刻意保留的语义，本次迁移不动。</p>
 *
 * <h3>相对旧实现删掉的方法（AOSP 16 AIDL 为准）</h3>
 *
 * <p>旧实现（以及本类的初版迁移稿）还登记了 {@code resolveActivity(callingPackage,
 * ComponentName, UserHandle)} 作为「Android 11 及更早」的 {@code resolveLauncherActivityInternal}
 * 替代。AOSP 16 的 {@code frameworks/base/core/java/android/content/pm/ILauncherApps.aidl} 里
 * <b>没有</b>这个方法 —— 从 Android 12 起只保留 {@code resolveLauncherActivityInternal}。
 * 按契约 §8.2「{@code hooks.put} 的 key 必须在对应 .aidl 里存在」删除它；老 ROM 上
 * 「解析启动器 activity」这一条因此不再有 hook（与不装 hook 等价，不会误拦截）。</p>
 */
public final class LauncherAppsStub {

    private static final String TAG = "LauncherAppsStub";

    /** AIDL 的 {@code DESCRIPTOR}，逐字抄自 ILauncherApps.aidl。 */
    private static final String DESCRIPTOR = "android.content.pm.ILauncherApps";

    /** {@code ServiceManager} 里的名字（{@code Context.LAUNCHER_APPS_SERVICE} = "launcherapps"）。 */
    private static final String SERVICE = "launcherapps";

    private LauncherAppsStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; launcher apps hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("getLauncherActivities", new GetLauncherActivitiesHook());
            hooks.put("resolveLauncherActivityInternal", new ResolveLauncherActivityHook());
            hooks.put("isPackageEnabled", new IsPackageEnabledHook());
            hooks.put("isActivityEnabled", new IsActivityEnabledHook());
            hooks.put("getApplicationInfo", new GetApplicationInfoHook());
            // 建议栏（Android 11+）：虚拟应用不该出现在「猜你想用」里，也不该因为
            // 「真实 PMS 不认识这个包」而抛异常。
            hooks.put("shouldHideFromSuggestions", new HideFromSuggestionsHook());

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // 注册期异常在 HookManager.init() 的早期路径上，抛出去会打断后面所有服务。
            Log.e(TAG, "unable to register launcher apps hooks", t);
        }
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
    static final class GetLauncherActivitiesHook extends BinderMethodHook {
        private static final String METHOD = "getLauncherActivities";

        @Override
        protected Object beforeHook(Object[] args) {
            final String packageName = virtualTarget(args);
            if (packageName == null) {
                return forward(METHOD, args);
            }
            final List<ResolveInfo> activities = queryLauncherActivities(packageName);
            if (activities == null || activities.isEmpty()) {
                return ParceledListSliceCompat.create(Collections.emptyList());
            }
            if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) {
                // Android 11 及更早：切片元素就是 ResolveInfo
                // （LauncherAppsService.getLauncherActivities 返回 ParceledListSlice<ResolveInfo>），
                // 可以原样交给客户端。
                return ParceledListSliceCompat.create(new ArrayList<>(activities));
            }
            final Object internal = buildLauncherActivityInfoList(activities);
            if (internal != null) {
                return internal;
            }
            // 隐藏类构造失败：回空切片比返回 null（客户端会 NPE）或让系统抛异常安全。
            return ParceledListSliceCompat.create(Collections.emptyList());
        }

        /** 命中了虚拟包就一定给出非 null 结果，所以只在「转发」分支上需要 null 认领。 */
        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /** {@code resolveLauncherActivityInternal(callingPackage, ComponentName, UserHandle)}。 */
    static final class ResolveLauncherActivityHook extends BinderMethodHook {
        private static final String METHOD = "resolveLauncherActivityInternal";

        @Override
        protected Object beforeHook(Object[] args) {
            final ComponentName component = firstComponent(args);
            if (component == null || !isVirtualPackage(component.getPackageName())) {
                return forward(METHOD, args);
            }
            final ActivityInfo info = BPackageManager.get().getActivityInfo(component, 0,
                    BClient.getUserId());
            if (info == null) {
                return null;
            }
            final ResolveInfo resolveInfo = new ResolveInfo();
            resolveInfo.activityInfo = info;
            final Object internal = buildLauncherActivityInfoList(
                    Collections.singletonList(resolveInfo));
            return internal != null ? firstOf(internal) : null;
        }

        /** 真实服务 / 本 hook 都可能回答 null（虚拟包没有这个 activity），必须认领。 */
        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /** {@code isPackageEnabled(callingPackage, packageName, UserHandle)}。 */
    static final class IsPackageEnabledHook extends BinderMethodHook {
        private static final String METHOD = "isPackageEnabled";

        @Override
        protected Object beforeHook(Object[] args) {
            if (virtualTarget(args) != null) {
                return Boolean.TRUE;
            }
            final Object result = forward(METHOD, args);
            // forward 失败（callQuietly 给 null）时按「未启用」截断，不退回原始转发 ——
            // 那会带着访客 callingPackage 再打一次真实服务并抛 SecurityException。
            return result != null ? result : Boolean.FALSE;
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /** {@code isActivityEnabled(callingPackage, ComponentName, UserHandle)}。 */
    static final class IsActivityEnabledHook extends BinderMethodHook {
        private static final String METHOD = "isActivityEnabled";

        @Override
        protected Object beforeHook(Object[] args) {
            final ComponentName component = firstComponent(args);
            if (component != null && isVirtualPackage(component.getPackageName())) {
                // 服务端包表里能查到具体 Activity 才算启用。
                return BPackageManager.get().getActivityInfo(component, 0,
                        BClient.getUserId()) != null;
            }
            final Object result = forward(METHOD, args);
            return result != null ? result : Boolean.FALSE;
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /** {@code getApplicationInfo(callingPackage, packageName, flags, UserHandle)}。 */
    static final class GetApplicationInfoHook extends BinderMethodHook {
        private static final String METHOD = "getApplicationInfo";

        @Override
        protected Object beforeHook(Object[] args) {
            final String packageName = virtualTarget(args);
            if (packageName != null) {
                final int flags = flagsIndex(args);
                return BPackageManager.get().getApplicationInfo(packageName, flags,
                        BClient.getUserId());
            }
            return forward(METHOD, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /**
     * {@code shouldHideFromSuggestions(String packageName, UserHandle)}：恒 {@code true}。
     *
     * <p>旧实现是 {@code ResultStaticMethodHook(..., Boolean.TRUE)}，这里保持。注意它没有
     * callingPackage 参数，所以不需要走 {@link #forward}。</p>
     */
    static final class HideFromSuggestionsHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            return Boolean.TRUE;
        }
    }

    // ---------------------------------------------------------------- 辅助

    private static boolean isVirtualPackage(String packageName) {
        return packageName != null
                && BPackageManager.get().isInstalled(packageName, BClient.getUserId());
    }

    /** 服务端查询「这个包所有带 LAUNCHER 类别的 Activity」。 */
    private static List<ResolveInfo> queryLauncherActivities(String packageName) {
        final android.content.Intent intent = new android.content.Intent(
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
            final Class<?> internalClass = Class.forName(
                    "android.content.pm.LauncherActivityInfoInternal");
            final Class<?> incrementalClass = Class.forName(
                    "android.content.pm.IncrementalStatesInfo");
            final android.os.UserHandle user = android.os.Process.myUserHandle();
            final List<Object> list = new ArrayList<>(activities.size());
            for (ResolveInfo resolveInfo : activities) {
                final ActivityInfo info = resolveInfo.activityInfo;
                if (info == null) {
                    continue;
                }
                final Object internal = newLauncherActivityInfo(internalClass, incrementalClass,
                        info, user);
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
            final Object incremental = incrementalClass.getConstructor(int.class).newInstance(0);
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
        final List<?> list = ParceledListSliceCompat.getList(slice);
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
            final String value = (String) args[i];
            if (isVirtualPackage(value)) {
                return value;
            }
        }
        return null;
    }

    /**
     * 交给真实服务之前改写 {@code callingPackage}，再问一次真实服务。
     *
     * <p>{@code LauncherAppsService} 会用 {@code callingPackage} 做
     * {@code checkCallerIsSameApp}（包名 ↔ uid 必须对上）。访客传的是自己的包名、
     * 而 uid 是宿主 uid，不改写就是
     * {@code SecurityException: Package <guest> does not belong to uid <host>}。</p>
     *
     * <p>native 拦截不能「改参数后放行」（未认领时转发的是调用方原始 Parcel，契约 §1），
     * 所以这里自己带改写后的参数再问一次真实服务。</p>
     */
    private static Object forward(String methodName, Object[] args) {
        rewriteCallingPackage(args);
        return NativeCalls.callQuietly(SERVICE, methodName, args);
    }

    private static void rewriteCallingPackage(Object[] args) {
        if (args == null || args.length == 0 || !(args[0] instanceof String)) {
            return;
        }
        final String host = ProcessCore.getInstance().getHostPackageName();
        final String calling = (String) args[0];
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
