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
            // link 只准备好状态、不注册；随后 setVPID(vpid) 再真正注册并阻塞等
            // clientconfig，配置到了 io 层按快照自动生效。
            initPreload();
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
    public static native void setVPID(int vpid);

    /**
     * 触发 preload 初始化（隐藏 / io / syscall 等模块）。
     * 与访客 vmpreload.so 的构造函数共用同一套模块回调，幂等。
     */
    //private
    public static native void initPreload();// early

    public static native void initIORedirect();

    /**
     * 覆写 {@code android.os.Build} 的静态字段（BRAND / MANUFACTURER / MODEL /
     * PRODUCT / DEVICE / BOARD / HARDWARE），使 guest 进程读到伪造的设备信息。
     * 必须在 ART 已启动后、业务代码读取 Build 字段之前调用。
     */
    public static native void fakeBuild();


    /**
     * hide 模块的策略位掩码，见 native 侧的 hide/hide_policy.h。
     *
     * <p>默认值只做“不改变内存可见性”的伪装（maps 行过滤 / 模块改名 / 属性与 Build
     * 伪造），不含相邻 VMA 合并、内存映射替换、整条删除探针模块 —— 那三项会改写
     * 扫描器（GameGuardian 等）看到的映射拓扑，导致其读不到进程内存。
     *
     * <p>位定义：
     * <ul>
     *   <li>1&lt;&lt;0 maps-filter —— 隐藏注入库的 maps 行（安全）</li>
     *   <li>1&lt;&lt;1 maps-merge —— 合并相邻 VMA（改写拓扑，已知会破坏扫描）</li>
     *   <li>1&lt;&lt;2 maps-cross-process —— 连别的进程的 maps 也改写</li>
     *   <li>1&lt;&lt;3 mem-replace —— 把模块映射换成匿名页（破坏性最强）</li>
     *   <li>1&lt;&lt;4 probe-module —— dl_iterate_phdr 里整条跳过 libvat_native.so</li>
     *   <li>1&lt;&lt;5 module-disguise —— 把注入库的 dlpi_name 换成 /apex 路径</li>
     *   <li>1&lt;&lt;6 fake-prop —— 伪造 __system_property_*</li>
     *   <li>1&lt;&lt;7 fake-build —— 伪造 android.os.Build 静态字段</li>
     * </ul>
     *
     * <p>调用前建议先 getHideFeatures() 取出当前值再按位修改，否则会整体覆盖。
     * 已经安装的 hook 不会被卸载；关闭某一项只是让它在之后的回调里不再改写。
     */
    public static native void setHideFeatures(int features);

    public static native int getHideFeatures();

    /** 库是否已经加载成功（加载失败时广播/自杀入口不可用）。 */
    public static boolean isLoaded() {
        return loaded;
    }

}