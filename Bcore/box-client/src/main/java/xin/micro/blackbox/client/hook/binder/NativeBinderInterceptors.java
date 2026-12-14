package xin.micro.blackbox.client.hook.binder;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import mirror.android.os.IDeviceIdentifiersPolicyService;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.proxies.pm.PackageManagerStub;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.Md5Utils;

/**
 * 走 native binder 拦截（而不是 {@code java.lang.reflect.Proxy}）的接口登记处。
 *
 * <p>这里的每一条都替代了一个原本继承 {@code BinderInvocationStub} 的 Stub。判据很明确：</p>
 *
 * <ul>
 *   <li>hook 语义是<b>截断型</b>（直接给出返回值），不需要「先调真实服务再改写结果」；</li>
 *   <li>参数能由 {@code AidlParcelCodec} 按方法声明解出来；</li>
 *   <li>不需要把代理 binder 塞进 {@code ServiceManager.sCache} 供别的组件再取。</li>
 * </ul>
 *
 * <p>收益：这条链路上不再有 {@code java.lang.reflect.Proxy} 对象流到 JNI 里。一旦有 native
 * 代码（系统库、厂商 so、framework 的 JNI）通过 JNI 回调那个 proxy，ART 的 CheckJNI 会因
 * {@code Proxy} 的 dex cache 与接口方法 dex_method_index 不同源而直接 abort —— 详见
 * {@code InvocationBridgeBinder} 顶部的分析。</p>
 *
 * <p>一个陷阱：{@link NativeBinderRegistry.Interface} 是按<b>接口</b>登记的，
 * 描述符字符串必须与 AIDL 生成代码里 {@code DESCRIPTOR} 常量逐字一致，否则 native 侧
 * 永远匹配不上（表现为「登记了但统计里 matched 不涨」）。</p>
 */
public final class NativeBinderInterceptors {
    private static final String TAG = "NativeBinderStubs";

    private NativeBinderInterceptors() {
    }

    /** 装 hook 并登记全部走 native 拦截的接口。幂等。 */
    public static void install() {
        try {
            NativeBinderRegistry.install();
            if (!NativeBinderRegistry.isInstalled()) {
                // native 拦截装不上：这些接口在本进程里就完全没有 hook 了。明确打日志，
                // 别让「设备序列号没被伪造」变成一个需要靠猜的现象。
                Log.w(TAG, "native binder interception is unavailable; "
                        + "the interfaces below stay un-hooked in this process");
                return;
            }
            registerDeviceIdentifiers();
            PackageManagerStub.register();
        } catch (Throwable t) {
            // 本方法是 HookManager.init() 的第一句，且在其 try 之外（addInjector/injectAll
            // 的防护还没生效）。抛出去会让整轮注入一个 stub 都不装，代价远大于「这套钩子
            // 不生效」。各组登记内部已各自降级，这里是最后一道。
            Log.e(TAG, "native binder interception setup failed; all binder hooks stay off", t);
        }
    }

    /**
     * {@code android.os.IDeviceIdentifiersPolicyService}：{@code getSerialForPackage}
     * 返回访客的伪序列号（宿主包名的 md5）。
     *
     * <p>原实现是 {@code DeviceIdentifiersPolicyStub}（继承 {@code BinderInvocationStub}），
     * 已经把 {@code device_identifiers} 从 {@code ServiceManager.sCache} 里换成了 proxy。
     * 现在不需要换缓存：调用发出时在本进程的 {@code IPCThreadState::transact} 上被拦下，
     * 就地回一个假的 String，请求根本没有离开进程。</p>
     */
    private static void registerDeviceIdentifiers() {
        Class<?> interfaceClass = IDeviceIdentifiersPolicyService.TYPE;
        if (interfaceClass == null) {
            // Android 8 之前没有这个接口；老 ROM 上跳过即可。
            Log.i(TAG, "IDeviceIdentifiersPolicyService is absent on this ROM, skip");
            return;
        }

        Map<String, BinderMethodHook> hooks = new HashMap<>();
        hooks.put("getSerialForPackage", new BinderMethodHook() {
            @Override
            protected Object beforeHook(Object[] args) {
                // 与旧实现逐字一致：不看参数，直接给宿主包名的 md5。
                // 用 beforeHook（而不是预先算好、固定返回值的 hook）是为了保持「每次调用现算」的语义，
                // 不引入「必须在某处初始化完成后才能登记」的隐藏时序依赖。
                return Md5Utils.md5(ProcessCore.getInstance().getHostPackageName());
            }
        });

        NativeBinderRegistry.register(new NativeBinderRegistry.Interface(
                "android.os.IDeviceIdentifiersPolicyService", interfaceClass, hooks));
    }
}
