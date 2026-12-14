package xin.micro.blackbox.client.hook.proxies.pm;

import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.ProviderInfo;
import android.content.pm.ResolveInfo;
import android.os.IBinder;
import android.os.Process;
import android.util.Log;

import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

import mirror.android.content.pm.IPackageManager;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.client.utils.AllFilesAccess;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.compat.ParceledListSliceCompat;

/**
 * {@code android.content.pm.IPackageManager} 的全部 hook，走 native binder 拦截。
 *
 * <p>本类原先是 {@code LitePackageManagerStub}（继承 {@code BinderInvocationStubX}、走
 * {@code java.lang.reflect.Proxy}）；迁到 native 后沿用 {@code PackageManagerStub} 这个名字。
 * 注入链整段消失：不再往
 * {@code ServiceManager.sCache} 里塞 proxy，不再改 {@code ActivityThread.sPackageManager}，
 * 也不再改 {@code ContextImpl.mPackageManager} / {@code ApplicationPackageManager.mPM}。
 * 那些字段里现在装的是<b>真实</b>的 {@code IPackageManager}，拦截发生在更下面的
 * {@code IPCThreadState::transact}，因此这条链路上不再有 {@code java.lang.reflect.Proxy}
 * 对象流到 JNI 里（CheckJNI 的 dex cache 错位 abort，见知识库 §3.3）。</p>
 *
 * <h3>与 {@code BinderInvocationStubX} 的两处能力差异，以及本类的应对</h3>
 *
 * <p>native 拦截拿不到目标 binder，也不能改写「未认领时原样转发出去」的那份事务，所以
 * 上面那套 stub 的两个杀手级能力在这里必须换一种写法：</p>
 *
 * <ol>
 *   <li><b>afterHook（先取真实结果再加工）</b>：不再需要。hook 自己调一次真实 PMS 即可 ——
 *       {@code binder_hook.c} 对「同一描述符已在本线程处理中」的调用会直接转给系统服务，
 *       这正是重入守卫存在的理由（{@link #callReal}）。</li>
 *   <li><b>beforeHook 里改 {@code args} 再转发</b>：native 转发送出的是调用方的原始
 *       Parcel，改了也没用。所以 {@code ReplaceBinderHooks.ReplaceFirstPkg} 那一族改成
 *       「自己带着改写后的参数问一次真实 PMS，把答案交回去」（{@link ReplaceFirstPkgHook}）。</li>
 * </ol>
 *
 * <p>两条都依赖同一个前提：本进程确实是访客进程（{@link #register()} 只在这种进程里被调）。
 * 参数解码走 {@code AidlParcelCodec}，按<b>方法声明类型</b>读；解不出来一律退回
 * {@code NOT_HANDLED} 原样转发，宁可少一个 hook 也不改写事务。</p>
 */
public final class PackageManagerStub {
    private static final String TAG = "PackageManagerStub";

    /** AIDL 的 {@code DESCRIPTOR}，必须与生成代码里的常量逐字一致。 */
    private static final String DESCRIPTOR = "android.content.pm.IPackageManager";

    private PackageManagerStub() {
    }

    /**
     * 登记 {@code package} 服务，把原先那批 {@code IPackageManager} hook 全部搬到
     * native 拦截上。幂等（由 {@link NativeBinderRegistry#register} 保证）。
     */
    public static void register() {
        final Class<?> interfaceClass = IPackageManager.TYPE;
        if (interfaceClass == null) {
            // @hide 接口解析失败：整套 PM hook 都退化成「什么都不拦」，必须显式说出来，
            // 否则表现是「虚拟应用的包查询全落到真实 PMS」这种需要靠猜的现象。
            Log.w(TAG, "IPackageManager is unavailable; package hooks stay un-installed");
            return;
        }

        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            bindQueryHooks(hooks);
            bindDenialHooks(hooks);
            bindRewriteHooks(hooks);
            bindEnumerationHooks(hooks);
            bindSignatureHooks(hooks);

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // 这里是 HookManager.init() 的早期路径：抛出去会把整轮注入打断，连带让后面
            // 所有服务都没有 hook。PM 这一套失败只意味着「包查询退回系统原样」，必须降级
            // 而不是崩掉初始化。最可能的来源是 ParceledListSlice 的构造器在老 ROM 上解析
            // 不到（VirtualOnlyHook 在注册期就要造空切片）。
            Log.e(TAG, "unable to register the package hooks; package queries stay un-hooked", t);
        }
    }

    // ---------------------------------------------------------------- 分组登记

    /** 「先问虚拟包，没有就交给真实 PMS」这一族。 */
    private static void bindQueryHooks(Map<String, BinderMethodHook> hooks) {
        hooks.put("getPackageInfo", new PackageInfoHook());
        hooks.put("getPackageInfoVersioned", new VersionedPackageInfoHook());
        hooks.put("getApplicationInfo", new ApplicationInfoHook());
        hooks.put("getActivityInfo", new ComponentInfoHook(ComponentKind.ACTIVITY));
        hooks.put("getServiceInfo", new ComponentInfoHook(ComponentKind.SERVICE));
        hooks.put("getReceiverInfo", new ComponentInfoHook(ComponentKind.RECEIVER));
        hooks.put("getProviderInfo", new ComponentInfoHook(ComponentKind.PROVIDER));
        hooks.put("resolveIntent", new ResolveIntentHook());
        hooks.put("resolveService", new ResolveServiceHook());
        hooks.put("resolveContentProvider", new ResolveContentProviderHook());
        hooks.put("queryContentProviders", new QueryContentProvidersHook());
        hooks.put("getTargetSdkVersion", new TargetSdkVersionHook());
        hooks.put("getPackagesHoldingPermissions", new PackagesHoldingPermissionsHook());
        hooks.put("isPackageAvailable", new VirtualAppAvailableHook());
        hooks.put("canForwardTo", new CanForwardToHook());
        // 共享库列表：虚拟包没有声明任何 shared library，真实服务对虚拟包名会抛
        // NameNotFoundException（Android 12+ 的 getSharedLibraries 带 packageName 参数）。
        // 必须用 VirtualOnlyHook：宿主 / 系统应用的共享库查询仍要真实结果，
        // 一律返回空切片会让 ShareTarget / 插件加载这类功能看不到系统库。
        //
        // 空切片按需构造：注册期就调 ParceledListSliceCompat.create() 的话，老 ROM 上
        // 构造器解析不到会直接抛 NPE，把下面所有 hook 一起带走。
        hooks.put("getSharedLibraries", new EmptySliceForVirtualHook());
        hooks.put("getDeclaredSharedLibraries", new EmptySliceForVirtualHook());
        // 暂停 / 隔离 / 停止状态：虚拟包在真实 PMS 里不存在，查询会抛异常或返回 true
        // （"stopped" 会让启动器把应用判成已停用）。
        hooks.put("isPackageStoppedForUser", new VirtualOnlyHook(Boolean.FALSE));
        hooks.put("isPackageQuarantinedForUser", new VirtualOnlyHook(Boolean.FALSE));
        hooks.put("isPackageSuspendedForUser", new VirtualOnlyHook(Boolean.FALSE));
        hooks.put("getSuspendedPackageAppExtras", new VirtualOnlyHook(null, true));
        hooks.put("getSuspendingPackage", new VirtualOnlyHook(null, true));
    }

    /**
     * 真实 PMS 上「必然抛权限 / 身份异常」的入口。
     *
     * <p>按守卫类型分流：{@code checkCallerIsSameApp(pkg)} 换包名就能过（{@link ReplaceFirstPkgHook}）；
     * {@code checkCallerIsSystem()} 或只认 {@code MANAGE_*} 权限的换包名无用，只能拦下来给
     * 类型正确的默认值。混用会让访客在启动路径上被未捕获的 {@code SecurityException}
     * 直接打死（见知识库 §3.5 的 NotificationManager 同类事故）。</p>
     */
    private static void bindDenialHooks(Map<String, BinderMethodHook> hooks) {
        // --- 只读 + 守卫是 checkCallerIsSameApp：带宿主包名代问即可通过 ---
        hooks.put("shouldShowRequestPermissionRationale",
                new ReplaceFirstPkgHook("shouldShowRequestPermissionRationale"));
        hooks.put("canRequestPackageInstalls",
                new ReplaceFirstPkgHook("canRequestPackageInstalls"));
        hooks.put("getPackageGids", new ReplaceFirstPkgHook("getPackageGids"));

        // --- 会改状态的接口：绝不能把目标包名改写成宿主包名 ---
        //
        // 这三个方法的第一个参数是「要作用在谁身上」，不是 callingPackage：
        //   setPackageStoppedState(pkg, stopped, userId)   → 改写后会停用/启用宿主自己
        //   revokeRuntimePermission(pkg, perm, userId)     → 改写后会吊销宿主的运行时权限
        //   setApplicationEnabledSetting(pkg, state, ...)  → 改写后会禁用宿主应用
        // 都是不可逆的破坏性副作用。虚拟包在真实 PMS 里不存在，本来也无从「停用」，
        // 所以对虚拟包直接当成功（no-op）返回，其余包原样透传。
        hooks.put("setPackageStoppedState", new NoOpForVirtualHook());
        hooks.put("revokeRuntimePermission", new NoOpForVirtualHook());
        hooks.put("setApplicationEnabledSetting", new NoOpForVirtualHook());

        // --- 只认 system / 只读操作：直接给安全默认值，别让异常冒到访客 ---
        hooks.put("addPermission", new ConstantHook(Boolean.TRUE));
        hooks.put("addPermissionAsync", new ConstantHook(Boolean.TRUE));
        hooks.put("removePermission", new ConstantHook(null, true));
        hooks.put("performDexOpt", new ConstantHook(Boolean.TRUE));
        hooks.put("performDexOptIfNeeded", new ConstantHook(Boolean.FALSE));
        hooks.put("performDexOptSecondary", new ConstantHook(Boolean.TRUE));
        hooks.put("performDexOptMode", new ConstantHook(Boolean.TRUE));
        hooks.put("addOnPermissionsChangeListener", new ConstantHook(null, true));
        hooks.put("removeOnPermissionsChangeListener", new ConstantHook(null, true));
        hooks.put("notifyDexLoad", new ConstantHook(null, true));
        hooks.put("notifyPackageUse", new ConstantHook(null, true));
        hooks.put("setInstantAppCookie", new ConstantHook(Boolean.FALSE));
        hooks.put("isInstantApp", new ConstantHook(Boolean.FALSE));
        hooks.put("setApplicationCategoryHint", new ConstantHook(null, true));
        hooks.put("setComponentEnabledSetting", new ConstantHook(null, true));
        hooks.put("setComponentEnabledSettings", new ConstantHook(null, true));

        // 老 ROM 上「所有文件访问」的权限判定走 IPackageManager，
        // R+ 才挪到 IPermissionManager（那里另有 hook）。
        hooks.put("checkPermission", new AllFilesAccessPermissionHook());
        hooks.put("checkUidPermission", new AllFilesAccessPermissionHook());
    }

    /** 「包名 / uid / 组件名 → 宿主」这一族。 */
    private static void bindRewriteHooks(Map<String, BinderMethodHook> hooks) {
        // uid → 包名反查：QQ/MSF 收到 binder 调用后会用 Binder.getCallingUid() 反查包名判断
        // 「是不是本应用发的」，查到宿主包名就丢弃请求
        // （MSF_Alive_Log found invalid uid call 10205），SSO 全链路超时。
        hooks.put("getPackagesForUid", new PackagesForUidHook());
        hooks.put("getNameForUid", new NameForUidHook());
        hooks.put("getNamesForUids", new NamesForUidsHook());
        hooks.put("getUidForSharedUser", new VirtualOnlyHook(-1));
        // getFlagsForUid / getPrivateFlagsForUid / isUidPrivileged 刻意<b>不</b> hook：
        // 它们的入参是 uid 而不是包名，而访客与宿主同 uid，一律回答 0/false 会把宿主
        // 自己的标志位一起改错（例如 isUidPrivileged(1000) 本应为 true）。
        // 这类查询对虚拟包的「存在性」没有影响，交给真实 PMS 即可。

        // 组件 / 应用启用状态：虚拟包在真实 PMS 里不存在，查到的是 DEFAULT(0)。
        // 不少启动器 / 组件管理器把 DEFAULT 当作「未明确启用」，直接把虚拟应用标成已停用。
        hooks.put("getComponentEnabledSetting", new ComponentEnabledHook());
        hooks.put("getApplicationEnabledSetting", new ApplicationEnabledHook());

        hooks.put("getInstallerPackageName", new InstallerPackageHook());
        hooks.put("getInstallSourceInfo", new InstallSourceInfoHook());
    }

    /** 「装着的应用列表 / 能匹配 Intent 的组件」这一族：虚拟 + 真实合并。 */
    private static void bindEnumerationHooks(Map<String, BinderMethodHook> hooks) {
        hooks.put("getInstalledPackages", new InstalledListHook(true));
        hooks.put("getInstalledApplications", new InstalledListHook(false));
        hooks.put("getAllPackages", new AllPackagesHook());
        hooks.put("queryIntentActivities",
                new QueryIntentHook("queryIntentActivities", QueryKind.ACTIVITIES));
        hooks.put("queryIntentReceivers",
                new QueryIntentHook("queryIntentReceivers", QueryKind.RECEIVERS));
        hooks.put("queryIntentServices",
                new QueryIntentHook("queryIntentServices", QueryKind.SERVICES));
        hooks.put("queryIntentContentProviders",
                new QueryIntentHook("queryIntentContentProviders", QueryKind.PROVIDERS));
    }

    private static void bindSignatureHooks(Map<String, BinderMethodHook> hooks) {
        // 签名校验：访客与宿主签名不同，checkSignatures(guest, guest) 在真实 PMS 上返回
        // SIGNATURE_NO_MATCH，常见的「是否被重新打包」自检会因此误判。
        hooks.put("checkSignatures", new CheckSignaturesHook());
        hooks.put("checkUidSignatures", new CheckUidSignaturesHook());
    }

    // ---------------------------------------------------------------- 通用 hook 基类

    /** 固定返回值；{@code interceptNull} 用于「正确答案就是 null」的接口。 */
    static final class ConstantHook extends BinderMethodHook {
        private final Object result;
        private final boolean interceptNull;

        ConstantHook(Object result) {
            this(result, false);
        }

        ConstantHook(Object result, boolean interceptNull) {
            this.result = result;
            this.interceptNull = interceptNull;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            return result;
        }

        @Override
        protected boolean returnsNullResult() {
            return interceptNull;
        }
    }

    /**
     * 「只对虚拟包生效」的固定返回值 hook。
     *
     * <p>比 {@link ConstantHook} 安全：宿主 / 系统应用的查询仍然交给真实 PMS，
     * 只有虚拟包（真实 PMS 必然不认识）才被拦下。参数里没有任何包名 / 组件名时不动。</p>
     *
     * <p>{@link #beforeHook} 与 {@link #returnsNullResult} 在 native 分发里是<b>同线程
     * 紧邻调用</b>（{@code NativeBinderRegistry.Interface#dispatch}），所以
     * {@link ThreadLocal} 传状态成立；用完即 remove，避免 binder 线程池复用带来残留。</p>
     */
    static final class VirtualOnlyHook extends BinderMethodHook {

        private final Object value;
        private final boolean interceptNull;
        private final ThreadLocal<Boolean> intercepted = new ThreadLocal<>();

        VirtualOnlyHook(Object result) {
            this(result, false);
        }

        VirtualOnlyHook(Object result, boolean interceptNull) {
            this.value = result;
            this.interceptNull = interceptNull;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            boolean hit = mentionsVirtualPackage(args);
            if (value != null) {
                // 有实际返回值时基类不会去问 returnsNullResult()，别把标记留在
                // ThreadLocal 里（binder 线程池是复用的，残留会跨请求存活）。
                intercepted.remove();
                return hit ? value : null;
            }
            intercepted.set(hit);
            return null;
        }

        @Override
        protected boolean returnsNullResult() {
            Boolean hit = intercepted.get();
            intercepted.remove();
            // 只有「真的命中虚拟包」并且这个 hook 声明了允许 null 结果时才生效。
            // 不能直接返回 interceptNull：那会让「非虚拟包」的查询也被本地吞成 null，
            // 宿主 / 系统应用的 getSuspendedPackageAppExtras 之类会被一并抹掉。
            return Boolean.TRUE.equals(hit) && interceptNull;
        }
    }

    /**
     * 对虚拟包「假装成功、什么都不做」；其余包原样转发。
     *
     * <p>专供<b>会改状态</b>的接口：把访客包名改写成宿主包名会作用到宿主自己身上
     * （停用宿主 / 吊销宿主权限），而虚拟包在真实 PMS 里又根本不存在，所以正确语义就是
     * 本地吞掉。返回 null 且 {@link #returnsNullResult()} 为 true，表示「这个事务已经处理完」。</p>
     */
    static final class NoOpForVirtualHook extends BinderMethodHook {

        private final ThreadLocal<Boolean> intercepted = new ThreadLocal<>();

        @Override
        protected Object beforeHook(Object[] args) {
            boolean intercept = mentionsVirtualPackage(args);
            intercepted.set(intercept);
            // 命中虚拟包 → 返回 null（配合 returnsNullResult()==true 即「本地成功」）；
            // 否则也返回 null，但那时会真的转发给真实服务。
            return null;
        }

        @Override
        protected boolean returnsNullResult() {
            Boolean intercepted = this.intercepted.get();
            this.intercepted.remove();
            return Boolean.TRUE.equals(intercepted);
        }
    }

    /**
     * 「把第一个装着的包名换成宿主包名，再问真实 PMS」—— {@code ReplaceBinderHooks.ReplaceFirstPkg}
     * 在 native 拦截下的等价物。
     *
     * <p>不能像以前那样「改 {@code args} 然后放行」：native 转发送出的是调用方的原始 Parcel，
     * 这里的 {@code args} 只是解码出来的副本，改了不会生效。所以由本 hook 带着改写后的参数
     * 自己调一次真实 PMS，把结果当成本次事务的返回值（{@link #callReal}）。</p>
     *
     * <p>找不到「装着的包名」时返回 {@code null} 让 native 原样转发，与不装 hook 时一致。</p>
     */
    static final class ReplaceFirstPkgHook extends BinderMethodHook {

        /**
         * 要代问的真实方法名。
         *
         * <p>{@link BinderMethodHook#beforeHook} 只有实参、没有 {@code Method}，而代问需要
         * 方法名，所以由注册处显式传入（本 hook 一个实例只挂一个方法名）。</p>
         */
        private final String methodName;

        ReplaceFirstPkgHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            final int index = firstInstalledIndex(args);
            if (index < 0) {
                return null;
            }
            final String host = ProcessCore.getInstance().getHostPackageName();
            if (host == null) {
                return null;
            }
            final Object[] rewritten = args.clone();
            rewritten[index] = host;
            return callReal(methodName, rewritten);
        }
    }

    /** 「所有文件访问」在旧版 {@code IPackageManager} 上的放行。 */
    static final class AllFilesAccessPermissionHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (AllFilesAccess.isSupported()
                    && AllFilesAccess.hasManageExternalStoragePermission(args)) {
                return PackageManager.PERMISSION_GRANTED;
            }
            return null;
        }
    }

    /** 虚拟包里装着 → 恒可用；否则交给真实 PMS。 */
    static final class VirtualAppAvailableHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String pkg = firstString(args);
            if (pkg != null && isVirtualPackage(pkg)) {
                return Boolean.TRUE;
            }
            return null;
        }
    }

    /** {@code canForwardTo(intent, resolvedType, sourceUserId, targetUserId)}：只允许同用户。 */
    static final class CanForwardToHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 3
                    && args[2] instanceof Integer && args[3] instanceof Integer) {
                return (int) args[2] == (int) args[3];
            }
            return null;
        }
    }

    // ---------------------------------------------------------------- 查询 hook

    static final class PackageInfoHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String packageName = firstString(args);
            if (packageName == null || !isVirtualPackage(packageName)) {
                return null;
            }
            long flags = flagsOf(argAt(args, 1));
            return BPackageManager.get().getPackageInfo(packageName, flags, BClient.getUserId());
        }
    }

    /**
     * {@code getPackageInfoVersioned(VersionedPackage, int, int)}。
     *
     * <p>Android 14+ 的 {@code ApplicationPackageManager#getPackageInfo} 走的就是这个入口
     * （{@code VersionedPackage} 带版本号，版本不匹配返回 null）。旧实现完全没 hook，
     * 于是访客的版本号查询全部落到真实 PMS → {@code NameNotFoundException}。</p>
     */
    static final class VersionedPackageInfoHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length == 0 || args[0] == null) {
                return null;
            }
            String packageName = versionedPackageName(args[0]);
            if (packageName == null || !isVirtualPackage(packageName)) {
                return null;
            }
            long flags = flagsOf(argAt(args, 1));
            PackageInfo info = BPackageManager.get().getPackageInfo(packageName, flags,
                    BClient.getUserId());
            if (info == null) {
                return null;
            }
            // VersionedPackage 带版本号：版本不一致时真实 PMS 会回答 null，
            // 这里保持同样语义，否则调用方会误判「已安装但版本不同」为「已安装同版本」。
            long requested = versionedPackageVersionCode(args[0]);
            if (requested >= 0 && info.getLongVersionCode() != requested) {
                return null;
            }
            return info;
        }
    }

    static final class ApplicationInfoHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String packageName = firstString(args);
            if (packageName == null || !isVirtualPackage(packageName)) {
                return null;
            }
            long flags = flagsOf(argAt(args, 1));
            return BPackageManager.get().getApplicationInfo(packageName, flags,
                    BClient.getUserId());
        }
    }

    /** 四种组件级查询（{@code ComponentName} + flags + userId）。 */
    static final class ComponentInfoHook extends BinderMethodHook {
        private final ComponentKind kind;

        ComponentInfoHook(ComponentKind kind) {
            this.kind = kind;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            ComponentName component = firstComponent(args);
            if (component == null || !isVirtualPackage(component.getPackageName())) {
                // 宿主 / 系统组件交给真实 PMS。
                return null;
            }
            long flags = flagsOf(argAt(args, 1));
            return query(component, flags);
        }

        private Object query(ComponentName component, long flags) {
            BPackageManager pm = BPackageManager.get();
            int userId = BClient.getUserId();
            switch (kind) {
                case ACTIVITY:
                    return pm.getActivityInfo(component, flags, userId);
                case SERVICE:
                    return pm.getServiceInfo(component, flags, userId);
                case RECEIVER:
                    return pm.getReceiverInfo(component, flags, userId);
                case PROVIDER:
                    return pm.getProviderInfo(component, flags, userId);
                default:
                    return null;
            }
        }
    }

    enum ComponentKind {
        ACTIVITY, SERVICE, RECEIVER, PROVIDER
    }

    static final class ResolveIntentHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            Intent intent = firstIntent(args);
            if (intent == null) {
                return null;
            }
            // 签名是 resolveIntent(Intent, String resolvedType, int flags, int userId)。
            String resolvedType = argAt(args, 1) instanceof String ? (String) args[1] : null;
            long flags = flagsOf(argAt(args, 2));
            // 虚拟包里没有就返回 null 交给真实 PMS：宿主与系统应用仍然要能被解析。
            return BPackageManager.get().resolveIntent(intent, resolvedType, flags,
                    BClient.getUserId());
        }
    }

    static final class ResolveServiceHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            Intent intent = firstIntent(args);
            if (intent == null) {
                return null;
            }
            String resolvedType = argAt(args, 1) instanceof String ? (String) args[1] : null;
            long flags = flagsOf(argAt(args, 2));
            return BPackageManager.get().resolveService(intent, flags, resolvedType,
                    BClient.getUserId());
        }
    }

    static final class ResolveContentProviderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String authority = firstString(args);
            if (authority == null) {
                return null;
            }
            long flags = flagsOf(argAt(args, 1));
            return BPackageManager.get().resolveContentProvider(authority, flags,
                    BClient.getUserId());
        }
    }

    /**
     * {@code queryContentProviders(processName, uid, flags, metaDataKey)}。
     *
     * <p>服务端本来就要按 (processName, uid) 过滤，但真实 PMS 对虚拟包名一无所知，
     * 所以这里必须整体接管而不是「有结果才拦」。</p>
     */
    static final class QueryContentProvidersHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            long flags = flagsOf(argAt(args, 2));
            List<ProviderInfo> providers = BPackageManager.get().queryContentProviders(
                    BClient.getVProcessName(), Process.myUid(), flags, BClient.getUserId());
            if (providers == null) {
                return null;
            }
            return ParceledListSliceCompat.create(providers);
        }
    }

    static final class TargetSdkVersionHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String packageName = firstString(args);
            if (packageName == null || !isVirtualPackage(packageName)) {
                return null;
            }
            ApplicationInfo info = BPackageManager.get().getApplicationInfo(packageName, 0,
                    BClient.getUserId());
            return info != null ? info.targetSdkVersion : 0;
        }
    }

    static final class PackagesHoldingPermissionsHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length == 0 || !(args[0] instanceof String[])) {
                return null;
            }
            String[] permissions = (String[]) args[0];
            long flags = flagsOf(argAt(args, 1));
            List<PackageInfo> holding = new ArrayList<>();
            for (PackageInfo info : virtualPackages(flags)) {
                if (info != null && holdsAll(info, permissions)) {
                    holding.add(info);
                }
            }
            if (holding.isEmpty()) {
                return null;
            }
            return ParceledListSliceCompat.create(holding);
        }
    }

    // ---------------------------------------------------------------- uid / 组件状态

    /**
     * {@code getPackagesForUid(uid)}：本进程 uid 与访客虚拟 uid 都回答
     * 「访客包名 + 宿主包名」。
     *
     * <p>把宿主包名一起返回很重要：{@code getPackageInfo(getPackagesForUid(uid)[0])} 这类
     * 代码路径依赖它指向一个真实存在的包；只给访客包名时，任何「顺手校验一下包名」的框架代码
     * 都会抛 {@code NameNotFoundException}。</p>
     */
    static final class PackagesForUidHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (!isOwnUid(args)) {
                return null;
            }
            String guest = BClient.getVPackageName();
            if (guest == null) {
                return null;
            }
            String host = ProcessCore.getInstance().getHostPackageName();
            if (host == null || host.equals(guest)) {
                return new String[]{guest};
            }
            return new String[]{guest, host};
        }
    }

    /** {@code getNameForUid(uid)}：声明返回 {@code String}，只能给单个包名。 */
    static final class NameForUidHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (!isOwnUid(args)) {
                return null;
            }
            return BClient.getVPackageName();
        }
    }

    /** {@code getNamesForUids(int[] uids)}：逐项映射，其它 uid 原样保留。 */
    static final class NamesForUidsHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length == 0 || !(args[0] instanceof int[])) {
                return null;
            }
            int[] uids = (int[]) args[0];
            String guest = BClient.getVPackageName();
            if (guest == null || uids.length == 0) {
                return null;
            }
            int ownUid = Process.myUid();
            int vuid = BClient.getVuid();
            boolean touched = false;
            String[] names = new String[uids.length];
            for (int i = 0; i < uids.length; i++) {
                // 虚拟进程真身以宿主 uid 运行，所以「本进程 uid」与「虚拟 uid」是同一个
                // 身份的两个视角，其余 uid 都不是本应用的。
                if (uids[i] == ownUid || uids[i] == vuid) {
                    names[i] = guest;
                    touched = true;
                }
            }
            return touched ? names : null;
        }
    }

    /** {@code getComponentEnabledSetting}：虚拟包恒 ENABLED。 */
    static final class ComponentEnabledHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            ComponentName component = firstComponent(args);
            if (component == null || !isVirtualPackage(component.getPackageName())) {
                return null;
            }
            return PackageManager.COMPONENT_ENABLED_STATE_ENABLED;
        }
    }

    /** {@code getApplicationEnabledSetting(packageName, userId)}：虚拟包恒 ENABLED。 */
    static final class ApplicationEnabledHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String packageName = firstString(args);
            if (packageName == null || !isVirtualPackage(packageName)) {
                return null;
            }
            return PackageManager.COMPONENT_ENABLED_STATE_ENABLED;
        }
    }

    /**
     * {@code getInstallerPackageName(packageName)}。
     *
     * <p>旧实现恒返回 {@code "com.android.vending"}，连宿主自己的包也返回它 ——
     * Google Play 自身与各种「是否来自官方商店」的检测都会因此走错分支。现在只对虚拟包回答。</p>
     */
    static final class InstallerPackageHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String packageName = firstString(args);
            if (packageName == null || !isVirtualPackage(packageName)) {
                return null;
            }
            return "com.android.vending";
        }
    }

    /** {@code getInstallSourceInfo(packageName)}：虚拟包没有安装来源，给 null。 */
    static final class InstallSourceInfoHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String packageName = firstString(args);
            if (packageName == null || !isVirtualPackage(packageName)) {
                return null;
            }
            return null;
        }

        @Override
        protected boolean returnsNullResult() {
            // 必须显式声明「我就是返回 null」：否则会被当成「不拦截」而转发给真实 PMS，
            // 那里对虚拟包名会抛 NameNotFoundException。
            return true;
        }
    }

    // ---------------------------------------------------------------- 列表 / 枚举

    /**
     * {@code getInstalledPackages} / {@code getInstalledApplications}：虚拟 + 真实合并去重。
     *
     * <p>旧实现只返回虚拟包列表，宿主与系统应用被整体抹掉：访客里的
     * {@code getInstalledApplications()} 只能看到自己，任何「列出设备上所有应用」的界面
     * （分享面板、应用锁、文件管理器）都会残缺；而 {@code queryIntentActivities} 又走合并，
     * 两者数量对不上会让排序 / 分页逻辑直接错乱。</p>
     *
     * <p>真实那一半由 {@link #callReal} 现取：native 的重入守卫会把这次嵌套调用直通给
     * 系统 PMS，等价于旧实现的 {@code afterHook(result)}。合并结果是<b>空</b>时返回
     * {@code null} 放行原事务，少一次本地重编码。</p>
     */
    static final class InstalledListHook extends BinderMethodHook {
        private final boolean packages;

        InstalledListHook(boolean packages) {
            this.packages = packages;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            long flags = flagsOf(argAt(args, 0));
            int userId = intOf(argAt(args, 1), BClient.getUserId());
            List<?> virtual = packages ? virtualPackages(flags) : virtualApplications(flags);
            if (virtual.isEmpty()) {
                // 没有虚拟包要插进去：原样转发即可，结果与真实服务逐字一致。
                return null;
            }
            // AIDL 里这两个方法的 flags 是 int（不是 long），代问时必须原样传 int。
            Object real = callReal(packages ? "getInstalledPackages" : "getInstalledApplications",
                    (int) flags, userId);
            List<Object> merged = new ArrayList<>(virtual.size() + 8);
            Set<String> seen = new LinkedHashSet<>();
            for (Object item : virtual) {
                String name = packageNameOf(item);
                if (name != null && seen.add(name)) {
                    merged.add(item);
                }
            }
            for (Object item : asObjectList(real)) {
                String name = packageNameOf(item);
                if (name != null && seen.add(name)) {
                    merged.add(item);
                }
            }
            return ParceledListSliceCompat.create(merged);
        }
    }

    /**
     * {@code getAllPackages()}：虚拟包名 + 真实包名合并。
     *
     * <p>只返回虚拟包名会让「枚举设备上所有包」的代码看不到宿主与系统应用；反过来
     * 只返回真实包名则连自己都看不见。合并去重才是与 {@code getInstalledPackages}
     * 一致的语义。</p>
     */
    static final class AllPackagesHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            List<String> virtual = new ArrayList<>();
            for (PackageInfo info : virtualPackages(0)) {
                if (info != null && info.packageName != null) {
                    virtual.add(info.packageName);
                }
            }
            if (virtual.isEmpty()) {
                return null;
            }
            Set<String> merged = new LinkedHashSet<>(virtual);
            Object real = callReal("getAllPackages");
            if (real instanceof List) {
                for (Object item : (List<?>) real) {
                    if (item instanceof String) {
                        merged.add((String) item);
                    }
                }
            }
            return new ArrayList<>(merged);
        }
    }

    /** {@code queryIntent*}：虚拟包结果 + 真实结果合并。 */
    static final class QueryIntentHook extends BinderMethodHook {
        private final String methodName;
        private final QueryKind kind;

        QueryIntentHook(String methodName, QueryKind kind) {
            this.methodName = methodName;
            this.kind = kind;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            Intent intent = firstIntent(args);
            if (intent == null) {
                return null;
            }
            String resolvedType = argAt(args, 1) instanceof String ? (String) args[1] : null;
            long flags = flagsOf(argAt(args, 2));
            int userId = intOf(argAt(args, 3), BClient.getUserId());
            List<ResolveInfo> virtual = queryVirtual(intent, resolvedType, flags);
            if (virtual == null || virtual.isEmpty()) {
                return null;
            }
            Object real = callReal(methodName, intent, resolvedType, (int) flags, userId);
            List<ResolveInfo> merged = new ArrayList<>(virtual);
            Set<String> seen = new LinkedHashSet<>();
            for (ResolveInfo info : virtual) {
                String key = componentKey(info);
                if (key != null) {
                    seen.add(key);
                }
            }
            List<ResolveInfo> actual = toResolveInfoList(real);
            if (actual != null) {
                for (ResolveInfo info : actual) {
                    String key = componentKey(info);
                    if (key != null && !seen.add(key)) {
                        continue;
                    }
                    merged.add(info);
                }
            }
            return ParceledListSliceCompat.create(merged);
        }

        private List<ResolveInfo> queryVirtual(Intent intent, String resolvedType, long flags) {
            BPackageManager pm = BPackageManager.get();
            int userId = BClient.getUserId();
            switch (kind) {
                case ACTIVITIES:
                    return pm.queryIntentActivities(intent, flags, resolvedType, userId);
                case RECEIVERS:
                    return pm.queryBroadcastReceivers(intent, flags, resolvedType, userId);
                case SERVICES:
                    return pm.queryIntentServices(intent, flags, resolvedType, userId);
                case PROVIDERS:
                    List<ProviderInfo> providers = pm.queryContentProviders(
                            BClient.getVProcessName(), Process.myUid(), flags, userId);
                    if (providers == null) {
                        return null;
                    }
                    List<ResolveInfo> resolved = new ArrayList<>(providers.size());
                    for (ProviderInfo info : providers) {
                        ResolveInfo ri = new ResolveInfo();
                        ri.providerInfo = info;
                        resolved.add(ri);
                    }
                    return resolved;
                default:
                    return null;
            }
        }
    }

    enum QueryKind {
        ACTIVITIES, RECEIVERS, SERVICES, PROVIDERS
    }

    static final class CheckSignaturesHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String pkg1 = argAt(args, 0) instanceof String ? (String) args[0] : null;
            String pkg2 = argAt(args, 1) instanceof String ? (String) args[1] : null;
            if (pkg1 == null || pkg2 == null) {
                return null;
            }
            if (pkg1.equals(pkg2) && isVirtualPackage(pkg1)) {
                return PackageManager.SIGNATURE_MATCH;
            }
            return null;
        }
    }

    /**
     * {@code checkUidSignatures(uid1, uid2)}：访客与宿主同 uid，同 uid 恒等。
     *
     * <p>真实 PMS 对 {@code checkUidSignatures(hostUid, hostUid)} 本来就返回 MATCH，
     * 所以只有「虚拟 uid」参与时才需要接管。</p>
     */
    static final class CheckUidSignaturesHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length < 2
                    || !(args[0] instanceof Integer) || !(args[1] instanceof Integer)) {
                return null;
            }
            int uid1 = (Integer) args[0];
            int uid2 = (Integer) args[1];
            if (uid1 == uid2 && uid1 == BClient.getVuid()) {
                return PackageManager.SIGNATURE_MATCH;
            }
            return null;
        }
    }

    // ---------------------------------------------------------------- 真实 PMS 调用

    /** 真实 {@code IPackageManager}（{@code $Stub$Proxy}）。按 binder 换代失效。 */
    private static volatile IBinder realBinder;
    private static volatile Object realProxy;

    private static final Map<String, Method> realMethods = new HashMap<>();

    /**
     * 在 hook 里再问一次<b>真实</b> PMS。
     *
     * <p>能这么做的原因是 native 侧的重入守卫：本次事务的描述符已经在本线程的「处理中」
     * 表里（{@code g_active}），因此这次嵌套 {@code transact} 会被直接转给系统服务，
     * 不会再回到 Java 的 hook 表里 —— 否则就是无限递归。</p>
     *
     * <p>失败返回 {@code null}，调用方按「真实结果为空」处理。</p>
     */
    private static Object callReal(String methodName, Object... args) {
        try {
            return invokeReal(methodName, args);
        } catch (Throwable t) {
            Log.w(TAG, "nested real call " + methodName + " failed", t);
            return null;
        }
    }

    private static Object invokeReal(String methodName, Object[] args) throws Throwable {
        final Object proxy = realPackageManager();
        final Method method = realMethod(methodName, args.length);
        if (proxy == null || method == null) {
            throw new IllegalStateException("no real IPackageManager for " + methodName);
        }
        try {
            return method.invoke(proxy, args);
        } catch (InvocationTargetException e) {
            Throwable cause = e.getCause();
            throw cause != null ? cause : e;
        }
    }

    private static Object realPackageManager() {
        IBinder binder = ServiceManager.getService.call("package");
        if (binder == null) {
            return null;
        }
        if (binder != realBinder) {
            Object proxy = IPackageManager.Stub.asInterface.call(binder);
            if (proxy == null) {
                return null;
            }
            realBinder = binder;
            realProxy = proxy;
        }
        return realProxy;
    }

    private static Method realMethod(String name, int argCount) {
        final String key = name + '@' + argCount;
        synchronized (realMethods) {
            Method cached = realMethods.get(key);
            if (cached != null) {
                return cached;
            }
            Class<?> type = IPackageManager.TYPE;
            if (type == null) {
                return null;
            }
            for (Method method : type.getMethods()) {
                if (method.getName().equals(name) && method.getParameterCount() == argCount) {
                    method.setAccessible(true);
                    realMethods.put(key, method);
                    return method;
                }
            }
            return null;
        }
    }

    // ---------------------------------------------------------------- 静态辅助

    private static boolean isVirtualPackage(String packageName) {
        return packageName != null
                && BPackageManager.get().isInstalled(packageName, BClient.getUserId());
    }

    private static boolean isOwnUid(Object[] args) {
        if (args == null || args.length == 0 || !(args[0] instanceof Integer)) {
            return false;
        }
        int uid = (Integer) args[0];
        return uid == Process.myUid() || uid == BClient.getVuid();
    }

    /** 参数里是否出现了「装着」的虚拟包名 / 组件。 */
    private static boolean mentionsVirtualPackage(Object[] args) {
        if (args == null) {
            return false;
        }
        for (Object arg : args) {
            if (arg instanceof String) {
                if (isVirtualPackage((String) arg)) {
                    return true;
                }
            } else if (arg instanceof ComponentName) {
                if (isVirtualPackage(((ComponentName) arg).getPackageName())) {
                    return true;
                }
            }
        }
        return false;
    }

    /** 「第一个装着的 String 参数」的下标；没有返回 -1。 */
    private static int firstInstalledIndex(Object[] args) {
        if (args == null) {
            return -1;
        }
        for (int i = 0; i < args.length; i++) {
            if (args[i] instanceof String
                    && BPackageManager.get().isInstalled((String) args[i], BClient.getUserId())) {
                return i;
            }
        }
        return -1;
    }

    private static Object argAt(Object[] args, int index) {
        return args != null && index >= 0 && index < args.length ? args[index] : null;
    }

    private static String firstString(Object[] args) {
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

    private static Intent firstIntent(Object[] args) {
        if (args == null) {
            return null;
        }
        for (Object arg : args) {
            if (arg instanceof Intent) {
                return (Intent) arg;
            }
        }
        return null;
    }

    /** 把 flags 参数（可能是 Integer 或 Long）统一成 long。 */
    private static long flagsOf(Object arg) {
        if (arg instanceof Long) {
            return (Long) arg;
        }
        if (arg instanceof Integer) {
            return ((Integer) arg).longValue();
        }
        return 0L;
    }

    private static int intOf(Object arg, int fallback) {
        return arg instanceof Integer ? (Integer) arg : fallback;
    }

    /** {@code VersionedPackage.getPackageName()}（API 26+ 的公开方法）。 */
    private static String versionedPackageName(Object versioned) {
        try {
            Object name = versioned.getClass().getMethod("getPackageName").invoke(versioned);
            return name instanceof String ? (String) name : null;
        } catch (Throwable ignored) {
            return null;
        }
    }

    /** {@code VersionedPackage.getLongVersionCode()}；取不到返回 -1（表示「不校验版本」）。 */
    private static long versionedPackageVersionCode(Object versioned) {
        try {
            Object code = versioned.getClass().getMethod("getLongVersionCode").invoke(versioned);
            if (code instanceof Long) {
                return (Long) code;
            }
            return -1L;
        } catch (Throwable ignored) {
            return -1L;
        }
    }

    /**
     * 「虚拟包的共享库列表是空的」。
     *
     * <p>等价于 {@code new VirtualOnlyHook(空切片, true)}，区别只在空切片<b>每次调用现造</b>：
     * {@link ParceledListSliceCompat#create} 在构造器解析不到的老 ROM 上会抛 NPE，而 hook 实例
     * 是在注册期一次性建好的 —— 那样一抛就会把整张表带走。现造失败则返回 {@code null} 放行，
     * 退化成「共享库查询照旧落到系统」，比整套包查询失效好得多。</p>
     */
    static final class EmptySliceForVirtualHook extends BinderMethodHook {

        @Override
        protected Object beforeHook(Object[] args) {
            if (!mentionsVirtualPackage(args)) {
                // 宿主 / 系统包：交给真实 PMS，别把它们的共享库也清空。
                return null;
            }
            try {
                // 非 null 返回值即「截断」：基类会直接把它当结果，不再问 returnsNullResult()。
                return ParceledListSliceCompat.create(Collections.emptyList());
            } catch (Throwable t) {
                Log.w(TAG, "cannot build an empty ParceledListSlice, forward instead", t);
                return null;
            }
        }
    }

    private static List<PackageInfo> virtualPackages(long flags) {
        List<PackageInfo> list = BPackageManager.get().getInstalledPackages(flags,
                BClient.getUserId());
        return list != null ? list : Collections.<PackageInfo>emptyList();
    }

    private static List<ApplicationInfo> virtualApplications(long flags) {
        List<ApplicationInfo> list = BPackageManager.get().getInstalledApplications(flags,
                BClient.getUserId());
        return list != null ? list : Collections.<ApplicationInfo>emptyList();
    }

    @SuppressWarnings("unchecked")
    private static List<Object> asObjectList(Object result) {
        if (result instanceof List) {
            return (List<Object>) result;
        }
        List<?> unwrapped = ParceledListSliceCompat.getList(result);
        if (unwrapped != null) {
            return (List<Object>) unwrapped;
        }
        return Collections.emptyList();
    }

    @SuppressWarnings("unchecked")
    private static List<ResolveInfo> toResolveInfoList(Object result) {
        if (result instanceof List) {
            return (List<ResolveInfo>) result;
        }
        List<?> unwrapped = ParceledListSliceCompat.getList(result);
        if (unwrapped != null) {
            return (List<ResolveInfo>) unwrapped;
        }
        return null;
    }

    /** 列表项（{@code PackageInfo} / {@code ApplicationInfo}）的包名。 */
    private static String packageNameOf(Object item) {
        if (item instanceof PackageInfo) {
            return ((PackageInfo) item).packageName;
        }
        if (item instanceof ApplicationInfo) {
            return ((ApplicationInfo) item).packageName;
        }
        return null;
    }

    private static String componentKey(ResolveInfo info) {
        if (info == null) {
            return null;
        }
        if (info.activityInfo != null) {
            return info.activityInfo.packageName + '/' + info.activityInfo.name;
        }
        if (info.serviceInfo != null) {
            return info.serviceInfo.packageName + '/' + info.serviceInfo.name;
        }
        if (info.providerInfo != null) {
            return info.providerInfo.packageName + '/' + info.providerInfo.name;
        }
        return null;
    }

    /** 虚拟包是否声明了全部给定权限。 */
    private static boolean holdsAll(PackageInfo info, String[] permissions) {
        if (permissions == null || permissions.length == 0) {
            return true;
        }
        if (info.requestedPermissions == null) {
            return false;
        }
        Set<String> requested = new LinkedHashSet<>();
        Collections.addAll(requested, info.requestedPermissions);
        for (String permission : permissions) {
            if (permission != null && !requested.contains(permission)) {
                return false;
            }
        }
        return true;
    }
}
