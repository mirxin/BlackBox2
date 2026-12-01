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


    /** 库是否已经加载成功（加载失败时广播/自杀入口不可用）。 */
    public static boolean isLoaded() {
        return loaded;
    }

}