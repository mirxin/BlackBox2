package xin.micro.blackbox.client.hook.proxies.am;

import static android.content.pm.PackageManager.GET_META_DATA;

import android.app.ActivityManager;
import android.app.IServiceConnection;
import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ProviderInfo;
import android.content.pm.ResolveInfo;
import android.net.Uri;
import android.os.IBinder;
import android.os.IInterface;
import android.os.Process;
import android.util.Log;

import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

import mirror.android.content.ContentProviderNative;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.AidlParcelCodec;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.hook.delegate.ServiceConnectionStubX;
import xin.micro.blackbox.client.hook.env.ClientSystemEnv;
import xin.micro.blackbox.client.hook.provider.FileProviderHandler;
import xin.micro.blackbox.client.hook.proxies.context.providers.ContentProviderStub;
import xin.micro.blackbox.client.managers.BActivityManager;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.client.stub.StubActivity;
import xin.micro.blackbox.client.utils.AllFilesAccess;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.entity.ClientConfig;
import xin.micro.blackbox.entity.am.RunningAppProcessInfo;
import xin.micro.blackbox.share.StubManifest;
import xin.micro.blackbox.utils.ComponentUtils;
import xin.micro.blackbox.utils.Reflector;
import xin.micro.blackbox.utils.compat.BuildCompat;

/**
 * Created by Milk on 3/30/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 *
 * <p>{@code android.app.IActivityManager} 的全部 hook，走 native binder 拦截
 * （{@link NativeBinderRegistry} + {@link BinderMethodHook}），服务名 {@code "activity"}。</p>
 *
 * <h3>迁移时删掉的东西</h3>
 *
 * <ul>
 *   <li>{@code extends ClassInvocationStub}、{@code getWho()} / {@code inject()}：不再往
 *       {@code ActivityManagerOreo.IActivityManagerSingleton} / {@code ActivityManagerNative.gDefault}
 *       的 {@code Singleton.mInstance} 里写 proxy，也不再碰
 *       {@code mirror.android.util.Singleton}。那些字段里现在装的是<b>真实</b>
 *       {@code IActivityManager}，拦截发生在更下面的 {@code IPCThreadState::transact}。</li>
 *   <li>{@code createProxyInvocation()} 与 {@link java.lang.reflect.Proxy}：整条动态代理链消失，
 *       因此也不再需要 {@code InvocationBridgeBinder} 那层「真实 Stub$Proxy 包 bridge」的绕行
 *       （它存在的唯一理由就是绕开 reflect.Proxy 的 dex cache 错位，见知识库 §3.3）。</li>
 * </ul>
 *
 * <h3>三条改写语义的变化（契约 §1）</h3>
 *
 * <p>native 拦截拿不到目标 binder，也不能改写「未认领时原样转发」的那份事务，所以：</p>
 *
 * <ol>
 *   <li>旧的 {@code method.invoke(who, args)}（转发）→ {@code askReal(method, args)}：
 *       自己带着（可能已就地改写的）参数再发一次真实事务。靠 {@code binder_hook.c} 的同接口
 *       重入闸门直通系统服务，不会递归。</li>
 *   <li>旧的 {@code afterHook(result)}（先取真实值再加工）→ 合并进 {@code beforeHook}：
 *       先 {@code askReal(...)} 拿到真实结果，就地加工后作为本次事务的返回值
 *       （例如 {@link GetRunningAppProcesses}、{@link GetContentProvider} 里的字段回写）。</li>
 *   <li>旧的「改 args 后放行」不再成立 —— 见第 1 条。</li>
 * </ol>
 *
 * <h3>关于方法名清单的版本差异（重要）</h3>
 *
 * <p>本类登记的 hook 名严格沿用迁移前 {@code addMethodHook(...)} 的位置。其中一批在<b>当前</b>
 * AOSP 的 {@code IActivityManager.aidl} 里已经不存在了（Q 起迁到了 {@code IActivityController} /
 * {@code IActivityClientController} / {@code IUriGrantsManager}），例如
 * {@code activityResumed}、{@code getCallingPackage}、{@code setTaskDescription}、
 * {@code getPersistedUriPermissions}、{@code grantUriPermissionFromOwner}。<b>刻意保留</b>：
 * {@code NativeBinderRegistry.Interface} 在注册期按<b>设备上真实的接口类</b>枚举方法
 * （{@code getMethods()} / {@code TRANSACTION_*} 常量），名字在本机不存在时只是登记了一条
 * 永不命中的规则，无副作用；而本项目的 {@code minSdk = 23}，老 ROM 的
 * {@code IActivityManager} 上这些方法确实在同一位置存在，删掉就等于回退老版本的虚拟化能力。</p>
 */
public final class ActivityManagerStub {
    public static final String TAG = "ActivityManagerStub";

    /**
     * AIDL 的 {@code DESCRIPTOR}，与 framework 里逐字一致（见契约 §5）。
     */
    private static final String DESCRIPTOR = "android.app.IActivityManager";
    /**
     * {@code ServiceManager} 里的名字。
     */
    private static final String SERVICE = "activity";

    private ActivityManagerStub() {
    }

    /**
     * 登记 {@code activity} 服务。幂等（由 {@link NativeBinderRegistry#register} 保证）。
     *
     * <p>本方法由 {@code NativeBinderInterceptors.install()} 调用；外层必须包
     * {@code catch (Throwable)} —— 注册期异常会打断 {@code HookManager.init()} 后续所有服务。</p>
     */
    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; activity hooks stay un-installed");
            return;
        }
        try {
            NativeBinderRegistry.register(new NativeBinderRegistry.Interface(
                    DESCRIPTOR, interfaceClass, buildHooks(), buildOutParams()));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register the activity hooks", t);
        }
    }

    // ---------------------------------------------------------------- 登记

    private static Map<String, BinderMethodHook> buildHooks() {
        final Map<String, BinderMethodHook> hooks = new HashMap<>();

        // --- 进程 / 内存（带 out 参数，方向表见 buildOutParams） ---
        hooks.put("getMemoryInfo", new GetMemoryInfo());
        hooks.put("getMyMemoryState", new GetMyMemoryState());
        hooks.put("getRunningAppProcesses", new GetRunningAppProcesses());

        // --- ContentProvider ---
        hooks.put("getContentProvider", new GetContentProvider());

        // --- Service ---
        hooks.put("startService", new StartService());
        hooks.put("stopService", new StopService());
        hooks.put("bindService", new BindService("bindService", false));
        hooks.put("bindIsolatedService", new BindService("bindIsolatedService", true));
        hooks.put("bindServiceInstance", new BindService("bindServiceInstance", true));
        hooks.put("unbindService", new UnbindService());
        hooks.put("publishService", new ForwardHook("publishService"));
        hooks.put("peekService", new PeekService());

        // --- IntentSender ---
        hooks.put("getIntentSender", new GetIntentSender("getIntentSender"));
        hooks.put("getIntentSenderWithFeature", new GetIntentSender("getIntentSenderWithFeature"));
        hooks.put("sendIntentSender", new ConstantHook(0));
        hooks.put("getPackageForIntentSender", new GetPackageForIntentSender());
        hooks.put("getUidForIntentSender", new GetUidForIntentSender());

        // --- 广播 / 注册器 ---
        hooks.put("broadcastIntent", new BroadcastIntent("broadcastIntent"));
        hooks.put("broadcastIntentWithFeature", new BroadcastIntent("broadcastIntentWithFeature"));
        hooks.put("registerReceiver", new RegisterReceiver());
        hooks.put("registerReceiverWithFeature", new RegisterReceiverWithFeature());
        hooks.put("unregisterReceiver", new ForwardHook("unregisterReceiver"));

        // --- Uri 授权 ---
        hooks.put("grantUriPermission", new GrantUriPermission());
        hooks.put("grantUriPermissionFromOwner", new ReplaceFirstPkgHook("grantUriPermissionFromOwner"));
        hooks.put("checkGrantUriPermission", new ReplaceFirstPkgHook("checkGrantUriPermission"));
        hooks.put("getPersistedUriPermissions", new ReplaceFirstPkgHook("getPersistedUriPermissions"));
        hooks.put("checkUriPermission", new ConstantHook(PackageManager.PERMISSION_GRANTED));

        // --- 权限 / 包名归类 ---
        // 「所有文件访问」：ActivityManager.checkComponentPermission / checkUidPermission、
        // 以及 PermissionManager 的静态缓存未命中，最后都落到 IActivityManager 的这两个入口。
        // 只对 MANAGE_EXTERNAL_STORAGE 放行，其它权限保持原样。
        hooks.put("checkPermission", new AllFilesAccessPermissionHook("checkPermission"));
        hooks.put("checkPermissionForDevice",
                new AllFilesAccessPermissionHook("checkPermissionForDevice"));
        hooks.put("getAppStartMode", new ReplaceLastPkgHook("getAppStartMode"));
        hooks.put("setAppLockedVerifying", new ReplaceFirstPkgHook("setAppLockedVerifying"));
        hooks.put("reportJunkFromApp", new ReplaceFirstPkgHook("reportJunkFromApp"));
        hooks.put("updateDeviceOwner", new ReplaceFirstPkgHook("updateDeviceOwner"));
        hooks.put("handleIncomingUser", new ReplaceSequencePkgHook("handleIncomingUser", 2));
        if (BuildCompat.isR()) {
            hooks.put("isTopActivityInFreeform", new ReplaceFirstPkgHook("isTopActivityInFreeform"));
        }

        // --- 旧的「空转 / 固定值」hook ---
        hooks.put("setRequestedOrientation", new ForwardHook("setRequestedOrientation"));
        hooks.put("registerUidObserver", new NoOpHook());
        hooks.put("unregisterUidObserver", new NoOpHook());
        hooks.put("updateConfiguration", new ConstantHook(Boolean.FALSE));

        // --- 历史退出原因 ---
        hooks.put("getHistoricalProcessExitReasons", new GetHistoricalProcessExitReasons());

        // ================= CommonStub：与 ActivityTaskManagerStub 共用的一组 =================
        //
        // 下面这些在迁移前就写在 ActivityManagerStub.onBindMethod() 里，位置保持不动。
        // 其中 activityResumed / activityDestroyed / getCallingPackage / getCallingActivity /
        // setTaskDescription / getPackageForToken / startNextMatchingActivity 在 R+ 的
        // IActivityManager 上已经搬走（见类注释），老 ROM 上仍在，故保留。
        hooks.put("startActivity", new CommonStub.StartActivity(SERVICE, 2));
        hooks.put("startActivities", new CommonStub.StartActivities(SERVICE, 2));
        hooks.put("activityDestroyed", new CommonStub.ActivityDestroyed(SERVICE));
        hooks.put("activityResumed", new CommonStub.ActivityResumed(SERVICE));
        hooks.put("finishActivity", new CommonStub.FinishActivity(SERVICE));
        hooks.put("getCallingPackage", new CommonStub.GetCallingPackage(SERVICE));
        hooks.put("getCallingActivity", new CommonStub.GetCallingActivity(SERVICE));
        hooks.put("getTasks", new CommonStub.GetTasks(SERVICE));
        hooks.put("setTaskDescription", new CommonStub.SetTaskDescription(SERVICE));
        hooks.put("getPackageForToken", new CommonStub.GetPackageForToken(SERVICE));
        hooks.put("startNextMatchingActivity", new CommonStub.StartNextMatchingActivity());

        // --- Ported from VirtualBox am/MethodProxies (simple, no manager surface needed) ---
        hooks.put("shouldUpRecreateTask", new CommonStub.ShouldUpRecreateTask());
        hooks.put("getPackageProcessState", new CommonStub.GetPackageProcessState());
        hooks.put("isUserRunning", new CommonStub.IsUserRunning());
        hooks.put("getCurrentUser", new CommonStub.GetCurrentUser(SERVICE));
        hooks.put("getServices", new CommonStub.GetServices(SERVICE));

        hooks.put("getPackageAskScreenCompat", new ReplaceSequencePkgHook("getPackageAskScreenCompat", 1));
        hooks.put("setPackageAskScreenCompat", new ReplaceSequencePkgHook("setPackageAskScreenCompat", 1));

        return hooks;
    }

    /**
     * {@code out} 参数方向表（契约 §6.3）。
     *
     * <p>AIDL 的 {@code out} 参数<b>不在 data 里</b>（Stub 侧造空对象）。按「全部 in」解码必然
     * 错位 → 末尾校验失败 → 整条 hook <b>静默失效</b>。本接口只有这两个方法带 out 参数
     * （逐条核对过 {@code IActivityManager.aidl}：全文仅 {@code getMemoryInfo} 与
     * {@code getMyMemoryState} 两处 {@code out}，没有 {@code inout}）：</p>
     *
     * <pre>
     * void getMemoryInfo(out ActivityManager.MemoryInfo outInfo);
     * void getMyMemoryState(out ActivityManager.RunningAppProcessInfo outInfo);
     * </pre>
     *
     * <p>两个都是「1 个参数、DIR_OUT」。另外两者都返回 {@code void}，因此对应的 hook 必须
     * {@code returnsNullResult() == true}，否则会被判成「不拦截」而原样转发（改写白做）。</p>
     */
    private static Map<String, int[]> buildOutParams() {
        final Map<String, int[]> outParams = new HashMap<>();
        outParams.put("getMemoryInfo", new int[]{AidlParcelCodec.DIR_OUT});
        outParams.put("getMyMemoryState", new int[]{AidlParcelCodec.DIR_OUT});
        return outParams;
    }

    // =================================================================== hook 基类

    /**
     * 是否是“开放”系统包（WebView / Camera / android ...）的服务绑定。
     */
    private static boolean isOpenSystemService(Intent intent) {
        // 既看显式 ComponentName，也看 Intent#setPackage() 指定的包，避免隐式 Intent 漏判。
        return intent != null
                && (ClientSystemEnv.isOpenPackage(intent.getComponent())
                || ClientSystemEnv.isOpenPackage(intent.getPackage()));
    }

    /**
     * 本类 hook 的公共基类。
     *
     * <p>统一 {@link #returnsNullResult()} 返回 {@code true}：本类的每个 hook 都「自己拥有回复」，
     * 不是「返回 null 表示放行」。放行一律显式写成 {@link #askReal}，见契约 §6.1。</p>
     */
    private abstract static class ActivityHook extends BinderMethodHook {
        /**
         * 带着（可能已就地改写的）参数问真实服务。
         */
        protected final Object askReal(String methodName, Object[] args) {
            return NativeCalls.callQuietly(SERVICE, methodName, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /**
     * 固定返回值。{@code void} 方法给它什么都不会被写进 reply（{@code writeResult} 自行处理）。
     */
    private static final class ConstantHook extends ActivityHook {
        private final Object value;

        ConstantHook(Object value) {
            this.value = value;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            return value;
        }
    }

    /**
     * 纯转发：语义与「不装 hook」完全一致，写在这里是为了让登记表把该事务也显式认领。
     */
    private static final class ForwardHook extends ActivityHook {
        private final String methodName;

        ForwardHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            return askReal(methodName, args);
        }
    }

    /**
     * {@code void} 的本地空转（{@code registerUidObserver} 之类，旧实现返回 0 也只是被丢弃）。
     */
    private static final class NoOpHook extends ActivityHook {
        @Override
        protected Object beforeHook(Object[] args) {
            return null;
        }
    }

    /**
     * 带 {@code out} 参数的 {@code void} 方法专用基类。
     *
     * <p>{@code void} + out 参数这两个条件凑在一起时必须同时做对两件事，否则 hook 一定失效
     * 或者给访客写回垃圾：</p>
     *
     * <ol>
     *   <li>{@code dispatch} 的判据是「{@code beforeHook} 返回 null <b>且</b> 未声明
     *       {@code returnsNullResult()} → 原样转发」。所以「已处理」必须靠一个<b>非 null</b>
     *       的返回值表示。{@code void} 方法这个返回值不会被写进 reply
     *       （{@code AidlParcelCodec.writeResult} 对 {@code void} 直接跳过返回值），
     *       所以可以安全地拿 {@link Boolean#TRUE} 当哨兵。</li>
     *   <li>写回 out 参数靠的是 {@code dispatch} 里那次
     *       {@code writeResult(reply, method, result, directions, args)}，它读的是<b>同一个</b>
     *       {@code args} 数组。所以填充必须<b>就地</b>写进 {@code args[0]}，
     *       不能返回一个新建的对象。</li>
     * </ol>
     *
     * <p>与 {@link ActivityHook} 的区别只在「代问失败时怎么退化」：{@code ActivityHook} 一律
     * 认领（{@code returnsNullResult()==true}），本类<b>不认领</b> —— 返回 null 让 native 用
     * 调用方的原始 Parcel 原样转发，由真实服务自己填 out 参数。比给访客一个全零的
     * {@code MemoryInfo} 安全得多（某些应用会按 0 内存做决策）。</p>
     */
    private abstract static class OutParamHook extends BinderMethodHook {
        /**
         * 要代问的真实方法名（一个实例只挂一个方法）。
         */
        private final String methodName;

        OutParamHook(String methodName) {
            this.methodName = methodName;
        }

        /**
         * 就地填充 {@code args} 里的 out 参数。
         *
         * @return true 表示填好了（本次事务就地完成）；false 表示填不出来，交给 native 转发
         */
        protected abstract boolean fillOut(Object[] args);

        /**
         * 代问真实服务：真实 {@code Stub$Proxy} 会把 out 参数写进<b>同一个</b>槽位，
         * 因此这里传的是 {@code args} 本身而不是副本。
         */
        protected final boolean askRealOut(Object[] args) {
            try {
                NativeCalls.call(SERVICE, methodName, args);
                return true;
            } catch (Throwable t) {
                Log.w(TAG, "real " + methodName + " failed; the transaction stays unclaimed", t);
                return false;
            }
        }

        @Override
        protected final Object beforeHook(Object[] args) {
            if (args == null) {
                return null;
            }
            return fillOut(args) ? Boolean.TRUE : null;
        }
    }

    /**
     * 把第一个「装着的包名」换成宿主包名，再问真实服务。
     */
    private static final class ReplaceFirstPkgHook extends ActivityHook {
        private final String methodName;

        ReplaceFirstPkgHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceFirstAppPkg(args);
            return askReal(methodName, args);
        }
    }

    /**
     * 把最后一个「装着的包名」换成宿主包名，再问真实服务。
     */
    private static final class ReplaceLastPkgHook extends ActivityHook {
        private final String methodName;

        ReplaceLastPkgHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceLastAppPkg(args);
            return askReal(methodName, args);
        }
    }

    /**
     * 把第 {@code sequence} 个 String 参数（按出现顺序，1 起）换成宿主包名，再问真实服务。
     *
     * <p>对应迁移前的 {@code ReplaceSpecPkgMethodHook}。优先按 {@code sequence} 定位；
     * 序列位上没有 String（例如前一个 String 参数这次是 null）时退回「最后一个 String」，
     * 那正是 {@code ReplaceSpecPkgMethodHook(name, -1)} 的含义。</p>
     */
    private static final class ReplaceSequencePkgHook extends ActivityHook {
        private final String methodName;
        private final int sequence;

        ReplaceSequencePkgHook(String methodName, int sequence) {
            this.methodName = methodName;
            this.sequence = sequence;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (MethodParameterUtils.replaceSequenceAppPkg(args, sequence) == null) {
                MethodParameterUtils.replaceLastAppPkg(args);
            }
            return askReal(methodName, args);
        }
    }

    // =================================================================== 进程 / 内存

    /**
     * 「所有文件访问」放行；其它权限原样交给真实服务。
     */
    private static final class AllFilesAccessPermissionHook extends ActivityHook {
        private final String methodName;

        AllFilesAccessPermissionHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (AllFilesAccess.isSupported()
                    && AllFilesAccess.hasManageExternalStoragePermission(args)) {
                return PackageManager.PERMISSION_GRANTED;
            }
            return askReal(methodName, args);
        }
    }

    /**
     * {@code getMemoryInfo(out ActivityManager.MemoryInfo)}。
     *
     * <p>访客与宿主同进程，看到的本来就是同一份内存数据，所以这里不做任何加工 —— 登记它的
     * 唯一理由是它是本接口<b>两个 out 参数方法之一</b>，必须带着方向表（见
     * {@link #buildOutParams()}）走一遍「解码 → 代问 → 把 out 回填进 reply」，
     * 否则该事务连解码都过不去。</p>
     *
     * <p>降级策略与其他 hook 不同：成功时返回 {@link Boolean#TRUE} 这个「非 null 哨兵」让
     * {@code dispatch} 认领本事务、把 {@code args[0]} 写回 reply；<b>失败时不认领</b>
     * （返回 null 且 {@code returnsNullResult()==false}），由 native 用调用方的原始 Parcel
     * 原样转发，真实服务自己填 out 参数。这样「代问失败」不会给访客一个全零的
     * {@code MemoryInfo}（那会让某些应用按 0 内存去做决策）。</p>
     */
    private static final class GetMemoryInfo extends OutParamHook {
        GetMemoryInfo() {
            super("getMemoryInfo");
        }

        @Override
        protected boolean fillOut(Object[] args) {
            return askRealOut(args);
        }
    }

    /**
     * {@code getMyMemoryState(out ActivityManager.RunningAppProcessInfo)}：回填真实状态后把
     * 进程名换成访客的。
     *
     * <p>和 {@link GetRunningAppProcesses} 同一个理由：真实结果里的 {@code processName} 是宿主
     * 进程名（{@code <host>:p0}），访客拿它做「我是不是主进程」这类自检会得出错误结论
     * （QQ/MSF 的 SSO 就靠这套判定，见 {@link GetRunningAppProcesses} 的长注释）。</p>
     */
    private static final class GetMyMemoryState extends OutParamHook {
        GetMyMemoryState() {
            super("getMyMemoryState");
        }

        @Override
        protected boolean fillOut(Object[] args) {
            if (!askRealOut(args)) {
                return false;
            }
            final String guestProcessName = BClient.getVProcessName();
            if (guestProcessName != null && args.length > 0
                    && args[0] instanceof ActivityManager.RunningAppProcessInfo) {
                ((ActivityManager.RunningAppProcessInfo) args[0]).processName = guestProcessName;
            }
            return true;
        }
    }

    // =================================================================== ContentProvider

    /**
     * 让 guest 看到「自己这一组进程」的完整列表，且每个进程都换成 guest 进程名。
     *
     * <p>QQ/MSF 就是靠这张表找同应用的兄弟进程：MSF 进程(:MSF)在连接建立时要回调
     * 主进程 com.tencent.mobileqq，并用调用方的 uid/pid 到这张表里校验来源。
     * 旧实现只把「当前 pid 自己」改名，于是从 MSF 进程看过去主进程仍然叫
     * xin.micro.blackboxa64:p0 —— MSF 判定「主进程不存在 / 调用方 uid 非法」
     * （QLog: isMainProcessExistWhenConnOpen:false、
     * MSF_Alive_Log found invalid uid call 10205），
     * 主进程发来的 SSO/ECDH 请求因此永远不被受理，30s 后超时(code=1013)，
     * KernelECDHServlet 拿到空包 → EOFException → QQ 显示无网络。</p>
     *
     * <p>服务端 BActivityManagerService#getRunningAppProcesses 本来就是正确实现
     * （按 package 取 BProcessManager 里该 guest 的所有进程并改名），这里优先用它；
     * 服务端不可用时退回「问真实服务 + 至少把当前进程改名」。</p>
     */
    private static final class GetRunningAppProcesses extends ActivityHook {
        @SuppressWarnings("unchecked")
        @Override
        protected Object beforeHook(Object[] args) {
            final String guestPackage = BClient.getVPackageName();
            if (guestPackage != null && BClient.getClientConfig() != null) {
                RunningAppProcessInfo processInfo =
                        BActivityManager.get().getRunningAppProcesses(guestPackage);
                if (processInfo != null && processInfo.appProcessInfoList != null
                        && !processInfo.appProcessInfoList.isEmpty()) {
                    return new ArrayList<>(processInfo.appProcessInfoList);
                }
            }
            // 服务端不可用时的兜底：保留旧的「至少把当前进程改名」的行为。
            Object result = askReal("getRunningAppProcesses", args);
            if (!(result instanceof List) || BClient.getClientConfig() == null) {
                return result;
            }
            final List<ActivityManager.RunningAppProcessInfo> processes =
                    (List<ActivityManager.RunningAppProcessInfo>) result;
            boolean findSelf = false;
            for (ActivityManager.RunningAppProcessInfo runningAppProcessInfo : processes) {
                if (runningAppProcessInfo.pid == Process.myPid()) {
                    runningAppProcessInfo.processName = BClient.getVProcessName();
                    findSelf = true;
                }
            }
            if (!findSelf) {
                processes.add(new ActivityManager.RunningAppProcessInfo(
                        BClient.getVProcessName(), Process.myPid(),
                        new String[]{BClient.getVPackageName()}));
            }
            return processes;
        }
    }

    // 说明：原先这里有一个 {@code ContentProviderWrapper}，用反射按签名去调
    // {@code ContentProviderStub.wrap(IInterface, String)}（那是批次 E 与批次 F 并行时的权宜）。
    // 现在 ContentProviderStub 已落地，改成直接静态调用。

    // =================================================================== Service

    /**
     * {@code getContentProvider}：把落给访客自己的 provider 换成虚拟实现，其余 provider 的
     * {@code ContentProviderHolder.provider} 包一层，好让 {@code AttributionSource} 里的包名
     * 被换成宿主的。
     *
     * <p>其余 provider 的包装走 {@code ContentProviderStub.wrap(IInterface, String)} ——
     * 它是<b>真实 Binder 外壳</b>（{@code ProviderCallBridge}），不是 reflect.Proxy。</p>
     */
    private static final class GetContentProvider extends ActivityHook {
        private static final String METHOD = "getContentProvider";

        /**
         * 把真实 {@code ContentProviderHolder.provider} 换成会改写调用者身份的包装。
         */
        private static void wrapForeignProvider(Object holder) {
            if (holder == null) {
                return;
            }
            try {
                Object provider = Reflector.with(holder).field("provider").get();
                if (!(provider instanceof IInterface)) {
                    return;
                }
                IInterface wrapped = ContentProviderStub.wrap(
                        (IInterface) provider, ClientCore.getInstance().getHostPackageName());
                if (wrapped != null) {
                    Reflector.with(holder).field("provider").set(wrapped);
                }
            } catch (Throwable t) {
                Log.w(TAG, "unable to wrap the content provider binder", t);
            }
        }

        private static int authIndex() {
            // 10.0 (Q) 起 getContentProvider 多了 callingPackage 参数，authority 后移一位。
            return BuildCompat.isQ() ? 2 : 1;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            final int authIndex = authIndex();
            if (args == null || authIndex >= args.length || !(args[authIndex] instanceof String)) {
                return askReal(METHOD, args);
            }
            final String auth = (String) args[authIndex];
            if (StubManifest.isStub(auth)) {
                return askReal(METHOD, args);
            }
            if (BuildCompat.isQ()) {
                // Q 起 getContentProvider 的第 2 个参数是 callingPackage。
                args[1] = ClientCore.getInstance().getHostPackageName();
            }
            if (auth.equals("settings") || auth.equals("media") || auth.equals("telephony")) {
                Object content = askReal(METHOD, args);
                xin.micro.blackbox.client.hook.delegate.ContentProviderDelegate
                        .update(content, auth);
                return content;
            }
            Log.d(TAG, "hook getContentProvider: " + auth);

            final ProviderInfo providerInfo = BPackageManager.get()
                    .resolveContentProvider(auth, GET_META_DATA, BClient.getUserId());
            if (providerInfo == null
                    || !providerInfo.packageName.equals(BClient.getVPackageName())) {
                Object content = askReal(METHOD, args);
                wrapForeignProvider(content);
                return content;
            }

            // 目标 provider 属于访客自己：改走 stub provider 的 authority，并把 userId 收敛到 0
            // （虚拟 provider 永远在「虚拟用户 0」下，真实 AMS 不认识访客的 userId）。
            IBinder providerBinder = null;
            if (BClient.getVpid() != -1) {
                ClientConfig clientConfig = BActivityManager.get()
                        .initProcess(providerInfo.packageName, providerInfo.processName,
                                BClient.getUserId());
                if (clientConfig.vpid != BClient.getVpid()) {
                    providerBinder = BActivityManager.get()
                            .acquireContentProviderClient(providerInfo);
                }
                args[authIndex] = StubManifest.getStubAuthorities(clientConfig.vpid);
                final int userIndex = authIndex + 1;
                if (userIndex < args.length) {
                    args[userIndex] = 0;
                }
            }
            Object content = askReal(METHOD, args);
            if (content == null) {
                return null;
            }
            try {
                Reflector.with(content).field("info").set(providerInfo);
            } catch (Throwable ignored) {
                // ROM 上 holder 字段名不同：只影响「显示哪个包的 provider 信息」，不值得中断。
            }
            if (providerBinder != null) {
                try {
                    Reflector.with(content)
                            .field("provider")
                            .set(ContentProviderNative.asInterface.call(providerBinder));
                } catch (Throwable t) {
                    Log.w(TAG, "unable to install the virtual provider binder", t);
                }
            }
            return content;
        }
    }

    /**
     * {@code startService}：虚拟应用的服务自己在服务端拉起，其它交给真实服务。
     */
    private static final class StartService extends ActivityHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length < 3 || !(args[1] instanceof Intent)) {
                return askReal("startService", args);
            }
            final Intent intent = (Intent) args[1];
            final String resolvedType = args[2] instanceof String ? (String) args[2] : null;
            ResolveInfo resolveInfo = BPackageManager.get()
                    .resolveService(intent, 0, resolvedType, BClient.getUserId());
            if (resolveInfo == null) {
                return askReal("startService", args);
            }
            return BActivityManager.get().startService(intent, resolvedType, false,
                    BClient.getUserId());
        }
    }

    /**
     * {@code stopService}：同上。
     */
    private static final class StopService extends ActivityHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length < 3 || !(args[1] instanceof Intent)) {
                return askReal("stopService", args);
            }
            final Intent intent = (Intent) args[1];
            final String resolvedType = args[2] instanceof String ? (String) args[2] : null;
            return BActivityManager.get().stopService(intent, resolvedType, BClient.getUserId());
        }
    }

    /**
     * {@code bindService} / {@code bindIsolatedService} / {@code bindServiceInstance}。
     *
     * <p>三条路径，判据见各分支注释：GMS 暂不支持；「开放」系统包（WebView / Camera /
     * android …）的服务是真实系统服务，必须原样交给真实 AMS（只换 callingPackage）；其余
     * 走虚拟服务端。<b>改参数后必须自己再发一次真实事务</b>（{@link #askReal}），
     * 因为 native 转发的是调用方的原始 Parcel。</p>
     */
    private static final class BindService extends ActivityHook {
        private final String methodName;
        /**
         * {@code bindIsolatedService} / {@code bindServiceInstance} 需要清空 instanceName，
         * 但只在「虚拟服务」上清 —— 系统包的沙箱子进程（WebView renderer 就绑在
         * bindIsolatedService 上）恰恰依赖 instanceName 为每个 renderer 创建独立沙箱进程。
         */
        private final boolean clearInstanceName;

        BindService(String methodName, boolean clearInstanceName) {
            this.methodName = methodName;
            this.clearInstanceName = clearInstanceName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length < 5 || !(args[2] instanceof Intent)) {
                return askReal(methodName, args);
            }
            final Intent intent = (Intent) args[2];
            final String resolvedType = args[3] instanceof String ? (String) args[3] : null;
            final IServiceConnection connection =
                    args[4] instanceof IServiceConnection ? (IServiceConnection) args[4] : null;

            // 暂不支持 gms
            if (ComponentUtils.isGmsService(intent)) {
                return 0;
            }

            // “开放”系统包（WebView / Camera / android ...）的服务是真实系统服务，
            // 必须原样交给真实 system AMS 绑定，不能再经过 BlackBox 服务端。
            //
            // 旧实现把这条路径也转发给 :black 做 resolve，于是有两个致命问题：
            //  1. :black 一旦被 Cached Apps Freezer 冻结，转发立即以
            //     "Transaction failed because process frozen" -> DeadObjectException
            //     结束，方法只能返回 0，绑定被丢弃。Chromium 的
            //     ChildProcessConnection 正好走 bindIsolatedService 绑定 WebView 沙箱
            //     子进程，于是日志被 "ChildProcessConnection.start failed, trying again"
            //     刷屏，WebView renderer 永远起不来；
            //  2. 即使 :black 活着，这类服务在虚拟 PM 里也解析不出 stub 目标，转发
            //     只是白白多一次跨进程往返。
            //
            // 因此这里短路为真实 AMS 调用：callingPackage 换成宿主包名（真实 AMS
            // 才能通过 uid 归属校验），其余参数（尤其是 instanceName）保持原样。
            if (isOpenSystemService(intent)) {
                replaceCallingPackage(args);
                return askReal(methodName, args);
            }

            if (clearInstanceName && args.length > 6) {
                // instanceName：虚拟服务不需要隔离实例。
                args[6] = null;
            }

            ResolveInfo resolveInfo = BPackageManager.get()
                    .resolveService(intent, 0, resolvedType, BClient.getUserId());
            if (resolveInfo != null) {
                Intent proxyIntent = BActivityManager.get().bindService(intent,
                        connection == null ? null : connection.asBinder(),
                        resolvedType,
                        BClient.getUserId());
                if (connection != null) {
                    args[4] = ServiceConnectionStubX.createProxy(connection, intent);
                }
                if (proxyIntent != null) {
                    args[2] = proxyIntent;
                    return askReal(methodName, args);
                }
            }
            return 0;
        }

        /**
         * 把真实 AMS 需要的 callingPackage 换成宿主包名。调用 package 参数的索引随签名版本
         * 不同（见子类的判断），但都在 resolvedType 之后、userId 之前。
         */
        private void replaceCallingPackage(Object[] args) {
            if ("bindService".equals(methodName)) {
                // Q 起 bindService 才有 callingPackage 参数（index 6），更早的版本没有。
                if (BuildCompat.isQ() && args.length > 6 && args[6] instanceof String) {
                    args[6] = ClientCore.getInstance().getHostPackageName();
                }
                return;
            }
            // bindIsolatedService / bindServiceInstance:
            // 0 caller, 1 token, 2 service, 3 resolvedType, 4 connection, 5 flags,
            // 6 instanceName, 7 callingPackage, 8 userId
            if (args.length > 7 && args[7] instanceof String) {
                args[7] = ClientCore.getInstance().getHostPackageName();
            }
        }
    }

    /**
     * {@code unbindService}：先在服务端注销，再把「我们自己包的连接对象」换回去，
     * 因为真实 AMS 记的是 {@link ServiceConnectionStubX} 那个 Binder。
     */
    private static final class UnbindService extends ActivityHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length < 1 || !(args[0] instanceof IServiceConnection)) {
                return askReal("unbindService", args);
            }
            IServiceConnection iServiceConnection = (IServiceConnection) args[0];
            BActivityManager.get()
                    .unbindService(iServiceConnection.asBinder(), BClient.getUserId());
            IServiceConnection delegate =
                    ServiceConnectionStubX.getDelegate(iServiceConnection.asBinder());
            if (delegate != null) {
                args[0] = delegate;
            }
            return askReal("unbindService", args);
        }
    }

    // =================================================================== IntentSender

    /**
     * {@code peekService}：服务的 binder 由服务端决定，拿不到就回 null（语义本来就是可空）。
     */
    private static final class PeekService extends ActivityHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length < 2 || !(args[0] instanceof Intent)) {
                return askReal("peekService", args);
            }
            final Intent intent = (Intent) args[0];
            final String resolvedType = args[1] instanceof String ? (String) args[1] : null;
            return BActivityManager.get()
                    .peekService(intent, resolvedType, BClient.getUserId());
        }
    }

    /**
     * {@code getIntentSender} / {@code getIntentSenderWithFeature}。
     *
     * <p>既要改参数（callingPackage → 宿主、PendingIntent flags 补 FLAG_IMMUTABLE、整批
     * Intent 换成宿主 stub activity 并把访客 URI 换成宿主 FileProvider 的），又要在拿到真实
     * {@code IIntentSender} 之后记一笔「这是谁造的」，好让
     * {@code getPackageForIntentSender} / {@code getUidForIntentSender} 回答访客而不是宿主。</p>
     */
    private static final class GetIntentSender extends ActivityHook {
        private final String methodName;

        GetIntentSender(String methodName) {
            this.methodName = methodName;
        }

        /**
         * {@code intents} 参数的位置：R+ 的 {@code getIntentSender} 前面多了 featureId。
         */
        private static int intentsIndex(Object[] args) {
            for (int i = 0; i < args.length; i++) {
                if (args[i] instanceof Intent[]) {
                    return i;
                }
            }
            return BuildCompat.isR() ? 6 : 5;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null) {
                return askReal(methodName, args);
            }
            MethodParameterUtils.replaceFirstAppPkg(args);
            final int intentsIndex = intentsIndex(args);
            if (intentsIndex < 0 || intentsIndex >= args.length
                    || !(args[intentsIndex] instanceof Intent[])) {
                return askReal(methodName, args);
            }
            final Intent[] intents = (Intent[]) args[intentsIndex];

            // Fix PendingIntent flags for compatibility with low targetSdk apps
            final int flagsIndex = intentsIndex + 2; // flags 在 intents 之后两位
            if (args.length > flagsIndex && args[flagsIndex] instanceof Integer) {
                int flags = (int) args[flagsIndex];
                // FLAG_IMMUTABLE (0x04000000) / FLAG_MUTABLE (0x02000000) 一个都没设时补 IMMUTABLE
                if ((flags & 0x06000000) == 0) {
                    flags |= 0x04000000;
                    args[flagsIndex] = flags;
                }
            }

            for (int i = 0; i < intents.length; i++) {
                Intent intent = intents[i];
                if (intent == null) {
                    continue;
                }
                // PendingIntent 里的 intent 会被真实 ATMS 长期持有，发送时同样要对它做
                // URI 授权检查。这里先换掉访客 provider 的 URI，否则「造一个分享用的
                // PendingIntent」这一步不崩，等到真正 send 时照样 SecurityException。
                intents[i] = FileProviderHandler.sanitizeIntent(intent);
                intents[i].setComponent(new ComponentName(
                        ClientCore.getInstance().getHostPackageName(),
                        StubActivity.P0.class.getName()));
            }

            Object result = askReal(methodName, args);
            // Ported from VirtualBox: remember the creator so getPackageForIntentSender()/
            // getUidForIntentSender() report the vapp instead of the host.
            if (result instanceof IInterface) {
                try {
                    BActivityManager.get().recordIntentSender(((IInterface) result).asBinder(),
                            BClient.getVPackageName(), BClient.getVuid());
                } catch (Throwable ignored) {
                    // best effort
                }
            }
            return result;
        }
    }

    /**
     * Ported from VirtualBox {@code am/MethodProxies.GetPackageForIntentSender}.
     */
    private static final class GetPackageForIntentSender extends ActivityHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof IInterface) {
                String pkg = BActivityManager.get()
                        .getPackageForIntentSender(((IInterface) args[0]).asBinder());
                if (pkg != null) {
                    return pkg;
                }
            }
            return askReal("getPackageForIntentSender", args);
        }
    }

    /**
     * Ported from VirtualBox {@code am/MethodProxies.GetUidForIntentSender}.
     */
    private static final class GetUidForIntentSender extends ActivityHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof IInterface) {
                int uid = BActivityManager.get()
                        .getUidForIntentSender(((IInterface) args[0]).asBinder());
                if (uid != -1) {
                    return uid;
                }
            }
            return askReal("getUidForIntentSender", args);
        }
    }

    // =================================================================== 广播 / 注册器

    /**
     * 访客调用 {@code ActivityManager.getHistoricalProcessExitReasons()} 时，进程 uid 属于宿主，
     * 而查询目标却是访客包名，AMS 的 {@code enforceDumpPermissionForPackage} 会把它当成
     * “普通应用查询别人的退出记录”，因缺少 {@code android.permission.DUMP} 抛
     * SecurityException（日志里 VA-Android17Diagnostics 的
     * "Failed to persist historical process exit snapshot" 就是它）。
     *
     * <p>虚拟容器里给访客伪造“历史退出原因”没有意义，也拿不到真实数据，直接在本地返回空
     * 列表：既绕开权限检查，也避免把宿主的进程退出记录泄漏给访客。</p>
     *
     * <p>AIDL 声明返回 {@code ParceledListSlice<ApplicationExitInfo>}。这里直接给 {@code List}，
     * 由 {@code AidlParcelCodec.writeResult} 按声明类型补上切片外层（它显式支持这种情形），
     * 因此不再需要迁移前那个「按 {@link Method} 的返回类型二选一」的分支。</p>
     */
    private static final class GetHistoricalProcessExitReasons extends ActivityHook {
        @Override
        protected Object beforeHook(Object[] args) {
            return new ArrayList<Object>();
        }
    }

    /**
     * {@code broadcastIntent} / {@code broadcastIntentWithFeature}。
     *
     * <p>顺序与迁移前一致：先让服务端造 shadow intent（并换掉访客 URI），再把整串
     * {@code String[]}（requiredPermissions / excludePermissions）清成 null —— 宿主并不真的
     * 持有访客声明的权限，带过去只会让 AMS 拒绝整个广播；最后把 userId 收敛到宿主用户
     * （{@link MethodParameterUtils#replaceBroadcastUserId}，理由见那个方法的注释）。</p>
     */
    private static final class BroadcastIntent extends ActivityHook {
        private final String methodName;

        BroadcastIntent(String methodName) {
            this.methodName = methodName;
        }

        private static int intentIndex(Object[] args) {
            for (int i = 0; i < args.length; i++) {
                if (args[i] instanceof Intent) {
                    return i;
                }
            }
            return 1;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null) {
                return askReal(methodName, args);
            }
            final int intentIndex = intentIndex(args);
            if (intentIndex < 0 || intentIndex >= args.length
                    || !(args[intentIndex] instanceof Intent)) {
                return askReal(methodName, args);
            }
            final Intent intent = (Intent) args[intentIndex];
            final String resolvedType = args.length > intentIndex + 1
                    && args[intentIndex + 1] instanceof String
                    ? (String) args[intentIndex + 1] : null;
            Intent proxyIntent = BActivityManager.get()
                    .sendBroadcast(intent, resolvedType, BClient.getUserId());
            if (proxyIntent != null) {
                // 带 grant 标志的广播同样要经过系统 UriGrantsManagerService 的授权检查，
                // 访客 provider 的 URI 一样会被拒；这里对服务端造出来的 shadow 副本做转换
                // （不改访客原 intent，它后面可能还要复用）。
                args[intentIndex] = FileProviderHandler.sanitizeIntent(proxyIntent);
            }
            for (int i = 0; i < args.length; i++) {
                if (args[i] instanceof String[]) {
                    args[i] = null;
                }
            }
            // 访客用 sendBroadcastAsUser(..., UserHandle) 指定 user 1 时，框架会拒绝
            // 跨用户广播并抛 SecurityException，访客再疯狂重试刷日志。
            // 这里把 userId 收敛到宿主用户，详见 replaceBroadcastUserId。
            MethodParameterUtils.replaceBroadcastUserId(args);
            return askReal(methodName, args);
        }
    }

    // Android 13 起动态接收器的 flags（与 android.content.Context 同名常量逐值一致）。
    private static final int RECEIVER_VISIBLE_TO_INSTANT_APPS = 0x1;
    private static final int RECEIVER_EXPORTED = 0x2;
    private static final int RECEIVER_NOT_EXPORTED = 0x4;

    /**
     * 归一化 registerReceiver 家族的 flags，避免把访客给的互斥组合原样送给 AMS。
     *
     * <p>AMS 对动态接收器会直接抛 {@link IllegalArgumentException}：
     * {@code RECEIVER_EXPORTED} 与 {@code RECEIVER_NOT_EXPORTED} 互斥，而
     * {@code RECEIVER_VISIBLE_TO_INSTANT_APPS} 只对导出的接收器有意义、同样不能和
     * {@code RECEIVER_NOT_EXPORTED} 同时出现。访客（或其 AndroidX 兼容层）可能把旧 flag
     * 和新 flag 叠在一起，宿主进程转发前必须先收敛：</p>
     *
     * <ul>
     *   <li>带了 {@code RECEIVER_NOT_EXPORTED}：清掉 {@code RECEIVER_EXPORTED} 与
     *       {@code RECEIVER_VISIBLE_TO_INSTANT_APPS}，保留「不导出」的安全语义，
     *       避免宿主的 receiver 暴露给其它应用；</li>
     *   <li>只带了 {@code RECEIVER_VISIBLE_TO_INSTANT_APPS}（没有指定导出状态）：
     *       补 {@code RECEIVER_EXPORTED}（框架语义：对 instant app 可见的接收器必须导出）；</li>
     *   <li>两者都没带：补 {@code RECEIVER_NOT_EXPORTED}。宿主 targetSdk 已大于等于 33，
     *       不补的话 AMS 会因缺少显式导出状态抛 {@code SecurityException}。</li>
     * </ul>
     */
    private static int normalizeReceiverFlags(int flags) {
        if ((flags & RECEIVER_NOT_EXPORTED) != 0) {
            return flags & ~(RECEIVER_EXPORTED | RECEIVER_VISIBLE_TO_INSTANT_APPS);
        }
        if ((flags & RECEIVER_EXPORTED) != 0) {
            return flags;
        }
        if ((flags & RECEIVER_VISIBLE_TO_INSTANT_APPS) != 0) {
            return flags | RECEIVER_EXPORTED;
        }
        return flags | RECEIVER_NOT_EXPORTED;
    }

    private static void normalizeReceiverFlags(Object[] args, int flagsIndex) {
        if (args == null || flagsIndex < 0 || flagsIndex >= args.length
                || !(args[flagsIndex] instanceof Integer)) {
            return;
        }
        args[flagsIndex] = normalizeReceiverFlags((Integer) args[flagsIndex]);
    }

    /**
     * {@code registerReceiver}：换掉 callerPackage，清空 requiredPermission（同广播），
     * 并归一化 flags。
     */
    private static final class RegisterReceiver extends ActivityHook {
        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceFirstAppPkg(args);
            if (args != null && args.length > 4) {
                args[4] = null;
            }
            // 签名：..., userId, flags —— flags 在 args[6]。
            normalizeReceiverFlags(args, 6);
            return askReal("registerReceiver", args);
        }
    }

    // =================================================================== Uri

    /**
     * {@code registerReceiverWithFeature}：换 callerPackage，并归一化 flags。
     *
     * <p>不换 callerPackage 的话 AMS 会看到「访客包名在宿主进程中注册」并抛
     * SecurityException。</p>
     *
     * <p>签名（IActivityManager.aidl）：caller、callerPackage、callingFeatureId、
     * receiverId、receiver、filter、requiredPermission、userId、flags。最后一个参数是
     * flags 而不是 userId，所以这里不能调 {@link MethodParameterUtils#replaceLastUserId}：
     * 那会把 flags 当成 vuid 改写，既改坏 userId，也可能把 flags 改成含互斥位的值。</p>
     */
    private static final class RegisterReceiverWithFeature extends ActivityHook {
        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceFirstAppPkg(args);
            // flags is args[8]
            normalizeReceiverFlags(args, 8);
            return askReal("registerReceiverWithFeature", args);
        }
    }

    // =================================================================== 小工具

    /**
     * {@code grantUriPermission}：userId 收敛到宿主，并把目标 URI 换成宿主 FileProvider 的 URI。
     *
     * <p>访客主动给别的应用授权（{@code Context#grantUriPermission}）时，URI 的 authority 属于
     * 访客自己的 provider，真实系统只会回答「你（宿主）不是这个 authority 的 owner」并抛
     * SecurityException。换成宿主 URI 后授权才落在真正会收到这次访问的那个 provider 上。</p>
     */
    private static final class GrantUriPermission extends ActivityHook {
        private static void replaceGuestUri(Object[] args) {
            if (args == null) {
                return;
            }
            for (int i = 0; i < args.length; i++) {
                if (args[i] instanceof Uri) {
                    Uri converted = FileProviderHandler.convertGuestUri(
                            BClient.getApplication(), (Uri) args[i]);
                    if (converted != null) {
                        args[i] = converted;
                    }
                    return;
                }
            }
        }

        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceLastUserId(args);
            replaceGuestUri(args);
            return askReal("grantUriPermission", args);
        }
    }
}
