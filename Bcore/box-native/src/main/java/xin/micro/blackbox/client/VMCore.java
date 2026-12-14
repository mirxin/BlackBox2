//
// Crreated by Micro
//
package xin.micro.blackbox.client;

import android.util.Log;

import androidx.annotation.Keep;

public class VMCore {
    public static final String TAG = "VMCoreJava";

    private static volatile boolean loaded = false;

    /** 手动加载，由调用方在合适的时机调用一次 */
    public static synchronized void load() {
        if (loaded) return;
        try {
            System.loadLibrary("vmcore");
            loaded = true;
            // 先把模块列表跑起来（hide / io / syscall 装 hook）。此时还不知道 vpid，
            // link 只准备好状态、不注册；随后 native_setVpid(vpid) 再真正注册并阻塞等
            // clientconfig，配置到了 io 层按快照自动生效。
            native_initPreload();
            Log.i(TAG, "vmcore library loaded successfully");
        } catch (UnsatisfiedLinkError e) {
            Log.e(TAG, "Failed to load vmcore library", e);
            throw e;
        }
    }


    /**
     * 告诉 native 本进程的 vpid，并触发 link 注册。
     *
     * <p>zygote fork 出来的 ART 进程环境里没有 {@code BOX_VPID}，只能由 Java 在拿到
     * {@code ClientConfig} 之后补上。native 侧会立刻用这个 vpid 向 link service 注册，
     * 并阻塞到 service 下发 clientconfig（目录前缀 / user id / 宿主包名 / 身份）为止；
     * 之后 io 重定向所需的配置就已齐全，不再需要 setUserId /
     * setInternalDirectoryPrefix / setExternalDirectoryPrefix / setHostPackageName。</p>
     */
    public static native void native_setVpid(int vpid);

    /**
     * 触发 preload 初始化（隐藏 / io / syscall 等模块）。
     * 与访客 vmpreload.so 的构造函数共用同一套模块回调，幂等。
     */
    //private
    public static native void native_initPreload();// early

    public static native void native_initIoRedirect();

    /**
     * 覆写 {@code android.os.Build} 的静态字段（BRAND / MANUFACTURER / MODEL /
     * PRODUCT / DEVICE / BOARD / HARDWARE），使 guest 进程读到伪造的设备信息。
     * 必须在 ART 已启动后、业务代码读取 Build 字段之前调用。
     */
    public static native void native_fakeBuild();

    /**
     * 安装 native binder 拦截：inline hook {@code libbinder} 的
     * {@code IPCThreadState::transact}，让框架 AIDL 调用在本进程内就地完成，
     * 不再依赖 {@code java.lang.reflect.Proxy}。
     *
     * <p>必须在 {@link #native_registerBinderInterface(String)} 之前调用一次 —— 登记项
     * 要携带这一步才造得出的 Java 令牌。返回 {@code false} 表示拦截装不上（缺 libbinder
     * 符号、inline hook 失败等），此时 Java 层应退回原有的 {@code BinderInvocationStub}
     * 路径，而不是中断启动。</p>
     */
    public static native boolean native_initBinderInterceptor();

    /**
     * 登记一个要被拦截的 AIDL 接口描述符（{@code DESCRIPTOR} 常量，全限定接口名）。
     *
     * <p>只有登记过的描述符才会被接管；其余事务在 native 侧只是「解个信封再直通」。
     * 返回 {@code false} 表示 native 拒绝（未安装 / 表满 / 描述符非法）。</p>
     */
    public static native boolean native_registerBinderInterface(String descriptor);

    /**
     * binder 拦截的计数快照：{@code [transacts, parsed, matched, intercepted]}。
     *
     * <p>排查「为什么这条调用没被拦」时看这四个数：{@code parsed < transacts} 说明大部分
     * 事务不是 AIDL 信封（RPC / 手写 Parcel）；{@code matched < parsed} 说明描述符没登记；
     * {@code intercepted < matched} 说明 Java 侧没认领（code 不认识 / 解码失败 / hook 未启用）。
     * 未安装时返回 null。</p>
     */
    public static native long[] native_binderStats();

    /** 库是否已经加载成功（加载失败时广播/自杀入口不可用）。 */
    public static boolean isLoaded() {
        return loaded;
    }

}
