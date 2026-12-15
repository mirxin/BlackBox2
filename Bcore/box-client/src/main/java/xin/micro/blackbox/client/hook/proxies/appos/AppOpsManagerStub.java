package xin.micro.blackbox.client.hook.proxies.appos;

import android.app.AppOpsManager;
import android.os.Process;
import android.util.Log;

import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.AllFilesAccess;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.compat.BuildCompat;

/**
 * {@code com.android.internal.app.IAppOpsService}（{@code ServiceManager} 名 {@code appops}）的
 * hook，走 native binder 拦截。
 *
 * <p>访客与宿主同 uid、包名却是访客自己的，appops 的每个入口都靠 (uid, packageName) 判断
 * 「这次调用属于谁」。因此本类把每条入口的 uid/包名对改写成宿主身份，再问真实服务。</p>
 *
 * <h3>与旧实现的差异</h3>
 * <ul>
 *   <li>不再继承 {@code BinderInvocationStub}，不再改写 {@code AppOpsManager.mService}、不再
 *       {@code replaceSystemService}。拦截点在 {@code IPCThreadState::transact} 上、早于 binder
 *       驱动，所有拿着真实 {@code IAppOpsService} 的对象都会命中。</li>
 *   <li>旧实现「改 {@code args} 后 {@code method.invoke}」在新模型下无效（native 转发用的是
 *       调用方的原始 {@code Parcel}），一律改成「改写 → 自己问一次真实服务 → 交回答案」，
 *       靠 {@code binder_hook.c} 的同接口重入闸门避免递归。</li>
 * </ul>
 *
 * <h3>{@code noteProxyOperation} 的 {@code AttributionSource}</h3>
 * <p>该方法第一个参数是 {@code in AttributionSource attributionSource}，不是包名字符串。
 * {@code AidlParcelCodec} 已经能把它解出来（走 {@code AttributionSourceState} +
 * {@code AttributionSource(AttributionSourceState)} 构造器，绕过
 * {@code enforceCallingUidAndPid()}，见 codec 顶部注释），所以拿到的是一个可改的真实对象。
 * 要改身份就反射改它的 {@code mAttributionSourceState} 里的 {@code uid} / {@code packageName}，
 * 写法与 {@code ContentProviderStub.replaceAttributionSource} 一致。</p>
 *
 * <h3>与另一边 {@code appops.SmtOpsManagerStub} 的关系</h3>
 * <p>两者共用同一套逻辑（三星 {@code smtops} 服务就是另一份 IAppOpsService 形态），
 * 所以 hook 实现全部放在本类的静态内部类里，由 {@code SmtOpsManagerStub} 复用。</p>
 */
public final class AppOpsManagerStub {

    private static final String TAG = "AppOpsManagerStub";

    /** AIDL 的 {@code DESCRIPTOR}，见 {@code com/android/internal/app/IAppOpsService.aidl}。 */
    static final String DESCRIPTOR = "com.android.internal.app.IAppOpsService";
    /** {@code Context.APP_OPS_SERVICE}。 */
    static final String SERVICE = "appops";

    /** {@code android.content.AttributionSource} 的类名（@hide，只能按名字比较）。 */
    static final String ATTRIBUTION_SOURCE = "android.content.AttributionSource";

    private AppOpsManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; appops hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            bindHooks(hooks, interfaceClass, SERVICE, DESCRIPTOR);

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // 注册期异常会打断 HookManager.init() 后续所有服务。appops 这一套失败只意味着
            // 「权限判定按访客身份落到真实服务」，必须降级而不是崩掉初始化。
            Log.e(TAG, "unable to register appops hooks", t);
        }
    }

    // ---------------------------------------------------------------- 登记

    /**
     * 把整套 appops hook 装进 {@code hooks}。
     *
     * <p>{@code SmtOpsManagerStub} 直接调用本方法复用（那里只换了服务名与描述符）。</p>
     */
    public static void bindHooks(Map<String, BinderMethodHook> hooks, Class<?> interfaceClass,
                                 String service, String descriptor) {
        // --- (uid, packageName) 成对改写的经典入口 ---
        // checkAudioOperation(int code, int usage, int uid, String packageName)
        put(hooks, interfaceClass, "checkAudioOperation",
                new UidPackageHook(service, "checkAudioOperation", 3));
        // checkPackage(int uid, String packageName)
        put(hooks, interfaceClass, "checkPackage", new UidPackageHook(service, "checkPackage", 1));
        // getOpsForPackage(int uid, String packageName, int[] ops)
        put(hooks, interfaceClass, "getOpsForPackage",
                new UidPackageHook(service, "getOpsForPackage", 1));
        // getPackagesForOps(int[] ops)：无包名参数，旧实现只是个转发 hook，等价于不登记。
        // resetAllModes(int reqUserId, String reqPackageName)：会改状态，见这个 hook 的注释。
        put(hooks, interfaceClass, "resetAllModes", new ResetAllModesHook(service));

        // --- check / note / start / finish 族：op 与包名的下标随入口而变 ---
        for (String name : new String[]{"checkOperation", "checkOperationRaw"}) {
            // checkOperation(int code, int uid, String packageName[, String attributionTag])
            put(hooks, interfaceClass, name,
                    new AllFilesAccessAppOpHook(service, descriptor, name, 0, 2, Kind.CHECK));
        }
        // startOperation(IBinder clientId, int code, int uid, String packageName, ...)
        put(hooks, interfaceClass, "startOperation",
                new AllFilesAccessAppOpHook(service, descriptor, "startOperation", 1, 3, Kind.NOTE));
        // finishOperation(IBinder clientId, int code, int uid, String packageName[, tag])：void
        put(hooks, interfaceClass, "finishOperation",
                new AllFilesAccessAppOpHook(service, descriptor, "finishOperation", 1, 3, Kind.FINISH));
        // noteOperation(int code, int uid, String packageName, ...)
        put(hooks, interfaceClass, "noteOperation",
                new AllFilesAccessAppOpHook(service, descriptor, "noteOperation", 0, 2, Kind.NOTE));

        // --- Android 12 / 13 上的 «ForDevice» 变体 ---
        //
        // 这几个在 Android 16 的 AIDL 里已经被删掉（设备维度并进了 attribution），但存量设备
        // 上仍然存在。旧实现逐个登记过它们，这里保持同样的覆盖面：put() 会按运行期探测决定
        // 要不要登记，不存在就跳过（不会留一条永不命中的规则）。
        //   checkOperationForDevice(int code, int uid, String packageName, int deviceId)
        //   checkOperationRawForDevice(int code, int uid, String packageName, String attrTag, int deviceId)
        for (String name : new String[]{"checkOperationForDevice", "checkOperationRawForDevice"}) {
            put(hooks, interfaceClass, name,
                    new AllFilesAccessAppOpHook(service, descriptor, name, 0, 2, Kind.CHECK));
        }
        //   noteOperationForDevice(int code, int uid, String packageName, ..., int deviceId)
        put(hooks, interfaceClass, "noteOperationForDevice",
                new AllFilesAccessAppOpHook(service, descriptor, "noteOperationForDevice", 0, 2,
                        Kind.NOTE));
        //   startOperationForDevice(IBinder clientId, int code, int uid, String packageName, ..., int deviceId)
        put(hooks, interfaceClass, "startOperationForDevice",
                new AllFilesAccessAppOpHook(service, descriptor, "startOperationForDevice", 1, 3,
                        Kind.NOTE));
        //   finishOperationForDevice(IBinder clientId, int code, int uid, String packageName, ..., int deviceId)
        put(hooks, interfaceClass, "finishOperationForDevice",
                new AllFilesAccessAppOpHook(service, descriptor, "finishOperationForDevice", 1, 3,
                        Kind.FINISH));

        // --- proxy op 族：一律回答「已允许」（沿用本工程原有策略） ---
        // noteProxyOperation(int code, in AttributionSource source, ...)：第一个参数是
        // AttributionSource 而不是包名，所以「猜包名」的下标传负数（这个分支本来也不读包名）。
        put(hooks, interfaceClass, "noteProxyOperation",
                new AllFilesAccessAppOpHook(service, descriptor, "noteProxyOperation", 0, -1,
                        Kind.NOTE_ALWAYS));
        put(hooks, interfaceClass, "startProxyOperation",
                new AllFilesAccessAppOpHook(service, descriptor, "startProxyOperation", 0, -1,
                        Kind.NOTE_ALWAYS));
        // finishProxyOperation(int code, in AttributionSource source, boolean)：void
        put(hooks, interfaceClass, "finishProxyOperation",
                new AllFilesAccessAppOpHook(service, descriptor, "finishProxyOperation", 0, -1,
                        Kind.FINISH));

        // --- R+ 才有的、带 callingPackage 的入口 ---
        if (BuildCompat.isR()) {
            for (String name : new String[]{
                    "reportRuntimeAppOpAccessMessageAndGetConfig",
                    "startWatchingAsyncNoted",
                    "extractAsyncOps"}) {
                put(hooks, interfaceClass, name, new ReplaceFirstPkgHook(service, name));
            }
        }
    }

    /** 只在接口确实声明了该方法时登记（不同 ROM / 版本上同名方法可能不存在）。 */
    static void put(Map<String, BinderMethodHook> hooks, Class<?> interfaceClass,
                    String name, BinderMethodHook hook) {
        if (find(interfaceClass, name) == null) {
            Log.i(TAG, "interface has no " + name + " on this ROM, skip");
            return;
        }
        hooks.put(name, hook);
    }

    static Method find(Class<?> interfaceClass, String name) {
        for (Method method : interfaceClass.getMethods()) {
            if (method.getName().equals(name)) {
                return method;
            }
        }
        return null;
    }

    // ---------------------------------------------------------------- 行为分类

    /** {@code AllFilesAccessAppOpHook} 的四种行为。 */
    enum Kind {
        /** {@code checkOperation*}：返回 int {@code MODE_ALLOWED}。 */
        CHECK,
        /** {@code noteOperation*} / {@code startOperation*}：按声明返回类型给「已允许」。 */
        NOTE,
        /** {@code finishOperation*}：返回 void。 */
        FINISH,
        /** {@code noteProxyOperation*}：对所有 op 都回答「已允许」。 */
        NOTE_ALWAYS
    }

    // ---------------------------------------------------------------- hook 实现

    /**
     * 改写 {@code (uid, packageName)} 成宿主身份后问真实服务。
     *
     * <p>与 {@code ReplaceUidAndPackageMethodHook.replaceUidAndPackage} 逐字一致：
     * {@code args[pkgIndex]} 换成宿主包名，{@code args[pkgIndex - 1]}（如果确实是 Integer）
     * 换成 {@code Process.myUid()}。</p>
     */
    static final class UidPackageHook extends BinderMethodHook {
        private final String service;
        private final String method;
        private final int pkgIndex;

        UidPackageHook(String service, String method, int pkgIndex) {
            this.service = service;
            this.method = method;
            this.pkgIndex = pkgIndex;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            replaceUidAndPackage(args, pkgIndex);
            return NativeCalls.callQuietly(service, method, args);
        }

        @Override
        protected boolean returnsNullResult() {
            // 这些方法都不是 void（int / List / boolean）。真实调用被 callQuietly 吞成 null 时
            // 若返回 null 又没声明，dispatch 会判成「不拦截」→ 转发<b>原始访客身份</b>参数 →
            // SecurityException 冒到访客。所以一律截断，由 dispatch 按声明返回类型写零值
            // （int → 0 == MODE_DEFAULT，语义安全；List → 空列表）。
            return true;
        }
    }

    /**
     * {@code resetAllModes(int reqUserId, String reqPackageName)}。
     *
     * <p>旧实现把 {@code args[0]} 置 0（当前用户）、{@code args[1]} 换宿主包名。这条路径会
     * <b>改状态</b>（清掉某个包的所有模式），所以包名必须换成宿主：访客包名在真实服务里
     * 根本不存在，清不到任何东西。</p>
     */
    static final class ResetAllModesHook extends BinderMethodHook {
        private static final String METHOD = "resetAllModes";
        private final String service;

        ResetAllModesHook(String service) {
            this.service = service;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null) {
                if (args.length > 0) {
                    args[0] = 0;
                }
                if (args.length > 1) {
                    args[1] = ProcessCore.getInstance().getHostPackageName();
                }
            }
            return NativeCalls.callQuietly(service, METHOD, args);
        }

        @Override
        protected boolean returnsNullResult() {
            // resetAllModes 声明 void：真实调用「成功但无返回值」必须算已处理，否则会被判成
            // 不拦截并转发原始参数，改写白做。
            return true;
        }
    }

    /**
     * 「所有文件访问」放行 + 兜底的 uid/包名改写。
     *
     * <p>逻辑照抄 {@code hook/base/AllFilesAccessAppOpHook}（那个类本轮会被删除，所以这里内联
     * 一份）。{@code noteOperation*} / {@code startOperation*} 的返回类型在版本间变过
     * （int → {@code SyncNotedAppOp}），不能写死某一种，必须按被 hook 方法的声明返回类型分派；
     * 返回 void 的 {@code finishOperation*} 直接截断，绝不透传给 system_server —— 我们从来没有
     * 真正 start 过这个 op。</p>
     */
    static final class AllFilesAccessAppOpHook extends BinderMethodHook {

        private final String service;
        private final String descriptor;
        private final String method;
        private final int opIndex;
        /** 包名参数下标；负数表示「不知道，也不猜」（proxy op 族）。 */
        private final int pkgIndex;
        private final Kind kind;
        /** 声明返回类型，首次使用时解析一次。 */
        private volatile Class<?> returnType;

        AllFilesAccessAppOpHook(String service, String descriptor, String method,
                                int opIndex, int pkgIndex, Kind kind) {
            this.service = service;
            this.descriptor = descriptor;
            this.method = method;
            this.opIndex = opIndex;
            this.pkgIndex = pkgIndex;
            this.kind = kind;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (kind == Kind.NOTE_ALWAYS) {
                // 代理 op 一律放行（沿用本工程既有策略），但 op 号仍要用真实的那一个：
                // SyncNotedAppOp#getOp() 会出现在 OnOpNotedCallback 里，填错 op 会把无关的
                // note 报成「所有文件访问」。
                Object noted = buildAllowedNote(opCode(args));
                return noted != null ? noted : NativeCalls.callQuietly(service, method, args);
            }
            if (AllFilesAccess.isManageExternalStorageOp(args, opIndex)) {
                switch (kind) {
                    case CHECK:
                        // checkOperation 系列在所有版本上都返回 int。
                        return AppOpsManager.MODE_ALLOWED;
                    case NOTE: {
                        Object noted = buildAllowedNote(AllFilesAccess.OP_MANAGE_EXTERNAL_STORAGE);
                        if (noted != null) {
                            return noted;
                        }
                        break;
                    }
                    case FINISH:
                        // 返回 void：本地当成功，不透传给 system_server。
                        return null;
                    default:
                        break;
                }
            }
            // 其它 op（或本 op 无法伪造返回值）：沿用原逻辑，把 (uid, package) 换成宿主身份。
            // 走真实服务前必须先把 AttributionSource 里的身份也换掉：proxy op 族的第一参数是
            // AttributionSource，带着访客包名落到真实 IAppOpsService 会抛
            // "Package <guest> does not belong to uid <host>"。
            rewriteAttributionSource(args);
            replaceUidAndPackage(args, pkgIndex);
            return NativeCalls.callQuietly(service, method, args);
        }

        @Override
        protected boolean returnsNullResult() {
            // 两种「beforeHook 返回 null 但事务必须留在本地」的情况：
            //   ① finishOperation 命中「所有文件访问」时的 void 截断；
            //   ② 真实调用被 callQuietly 吞成 null。
            // 退化成「转发原始参数」会把访客身份带进真实服务，所以一律截断。
            return true;
        }

        /** {@link #opIndex} 指向的 op 数值；取不到返回 -1。 */
        private int opCode(Object[] args) {
            if (args == null || opIndex < 0 || opIndex >= args.length) {
                return -1;
            }
            Object value = args[opIndex];
            return value instanceof Integer ? (Integer) value : -1;
        }

        /**
         * 按被 hook 方法的<b>声明返回类型</b>造一个「已允许」的 note 结果。
         *
         * <p>同时返回 int 与 {@code SyncNotedAppOp} 都不行：直接返回其中一种会在另一端被框架
         * 强转失败，把访客的调用栈打断。</p>
         *
         * @return int 版本、{@code SyncNotedAppOp} 版本，或 void 方法的 null
         */
        private Object buildAllowedNote(int opCode) {
            final Class<?> type = returnType();
            if (type == void.class) {
                return null;
            }
            if (type == int.class || type == Integer.class) {
                return AppOpsManager.MODE_ALLOWED;
            }
            if (type == boolean.class || type == Boolean.class) {
                return Boolean.TRUE;
            }
            // 声明返回 SyncNotedAppOp：构造失败时返回 null，由调用方回退真实实现 ——
            // 返回一个 mode 错误的实例比返回 null 更糟（调用方会当它「已拒绝」而非回退）。
            return AllFilesAccess.newAllowedSyncNotedAppOp(opCode, null, null);
        }

        /** 解析并缓存被 hook 方法的声明返回类型。 */
        private Class<?> returnType() {
            Class<?> cached = returnType;
            if (cached != null) {
                return cached;
            }
            try {
                Class<?> iface = NativeCalls.interfaceOf(descriptor);
                if (iface != null) {
                    for (Method candidate : iface.getMethods()) {
                        if (candidate.getName().equals(method)) {
                            cached = candidate.getReturnType();
                            break;
                        }
                    }
                }
            } catch (Throwable ignored) {
                // 解析失败按 void 处理：调用方会走「回退真实实现」那条路。
            }
            if (cached == null) {
                cached = void.class;
            }
            returnType = cached;
            return cached;
        }
    }

    /** 「把第一个装着的包名换成宿主包名，再问真实服务」。 */
    static final class ReplaceFirstPkgHook extends BinderMethodHook {
        private final String service;
        private final String method;

        ReplaceFirstPkgHook(String service, String method) {
            this.service = service;
            this.method = method;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceFirstAppPkg(args);
            return NativeCalls.callQuietly(service, method, args);
        }

        @Override
        protected boolean returnsNullResult() {
            // reportRuntimeAppOpAccessMessageAndGetConfig 返回 MessageSamplingConfig、
            // extractAsyncOps 返回 List、startWatchingAsyncNoted 返回 void：真实调用被
            // callQuietly 吞成 null 时不能退化成「转发访客身份参数」。
            return true;
        }
    }

    // ---------------------------------------------------------------- AttributionSource

    /**
     * 把 {@code args} 里的 {@code AttributionSource} 的身份改成宿主。
     *
     * <p>{@code noteProxyOperation} / {@code startProxyOperation} / {@code finishProxyOperation}
     * 的第一个参数是 {@code in AttributionSource}。{@code AidlParcelCodec} 解出来的是一个<b>真正
     * 的</b> {@code AttributionSource} 对象（走 {@code AttributionSourceState} +
     * {@code AttributionSource(AttributionSourceState)} 构造器，绕过了
     * {@code enforceCallingUidAndPid()}），所以可以直接就地改它内部的
     * {@code mAttributionSourceState}。</p>
     *
     * <p>不能只改 {@code packageName}：真实服务先比 uid 再比包名，两边必须一起换。也不能靠
     * {@code setAttributionSource} 一类的公开 API —— 那是 @hide 且会重建对象，
     * 反射改字段是 {@code ContentProviderStub.replaceAttributionSource} 已经在生产上验证过的路。</p>
     */
    static void rewriteAttributionSource(Object[] args) {
        if (args == null) {
            return;
        }
        for (Object arg : args) {
            if (arg == null || !ATTRIBUTION_SOURCE.equals(arg.getClass().getName())) {
                continue;
            }
            try {
                final Field stateField = arg.getClass().getDeclaredField("mAttributionSourceState");
                stateField.setAccessible(true);
                final Object state = stateField.get(arg);
                replaceAttributionSourceState(state);
                // 只处理第一个（每个方法最多一个 AttributionSource 参数）；但继续扫完也无害，
                // 这里 break 是因为后面的参数都是 message / 标志位。
                return;
            } catch (Throwable t) {
                Log.w(TAG, "unable to rewrite AttributionSource: " + t);
                return;
            }
        }
    }

    /**
     * 递归替换 {@code AttributionSourceState} 里的 uid / 包名。
     *
     * <p>{@code next} 在 framework 里是{@code AttributionSourceState[]}（链式代理），所以要处理
     * 数组形态 —— 与 {@code ContentProviderStub} 一致。</p>
     */
    private static void replaceAttributionSourceState(Object state) {
        if (state == null) {
            return;
        }
        if (state.getClass().isArray()) {
            for (Object item : (Object[]) state) {
                replaceAttributionSourceState(item);
            }
            return;
        }
        try {
            final Field uidField = state.getClass().getDeclaredField("uid");
            uidField.setAccessible(true);
            uidField.setInt(state, Process.myUid());

            final Field pkgField = state.getClass().getDeclaredField("packageName");
            pkgField.setAccessible(true);
            pkgField.set(state, ProcessCore.getInstance().getHostPackageName());

            try {
                final Field nextField = state.getClass().getDeclaredField("next");
                nextField.setAccessible(true);
                replaceAttributionSourceState(nextField.get(state));
            } catch (NoSuchFieldException ignored) {
                // 老版本没有 next 字段：正常。
            }
        } catch (Throwable t) {
            Log.w(TAG, "unable to rewrite AttributionSourceState: " + t);
        }
    }

    // ---------------------------------------------------------------- 静态辅助

    /** 与 {@code ReplaceUidAndPackageMethodHook.replaceUidAndPackage} 逐字一致。 */
    static void replaceUidAndPackage(Object[] args, int pkgIndex) {
        if (args == null || pkgIndex < 0 || pkgIndex >= args.length) {
            return;
        }
        args[pkgIndex] = ProcessCore.getInstance().getHostPackageName();
        int uidIndex = pkgIndex - 1;
        if (uidIndex >= 0 && args[uidIndex] instanceof Integer) {
            args[uidIndex] = Process.myUid();
        }
    }
}
