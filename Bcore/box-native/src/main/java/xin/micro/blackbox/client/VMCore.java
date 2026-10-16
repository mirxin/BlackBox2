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
            initPreload();

            Log.i(TAG, "vmcore library loaded successfully");
        } catch (UnsatisfiedLinkError e) {
            Log.e(TAG, "Failed to load vmcore library", e);
            throw e;
        }
    }


    /**
     * 触发宿主进程的 preload 初始化（隐藏模块等）。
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


    public static native void setUserId(int userId);
    public static native void setInternalDirectoryPrefix(String prefix);
    public static native void setExternalDirectoryPrefix(String prefix);
    public static native void setHostPackageName(String packageName);

    /** 库是否已经加载成功（加载失败时广播/自杀入口不可用）。 */
    public static boolean isLoaded() {
        return loaded;
    }

    /**
     * 把“立即自杀”指令广播给指定访客进程及其全部子进程（fire-and-forget）。
     *
     * <p>实现方式：宿主（本进程）通过 {@code sigqueue} 向目标进程发送一个带 magic 负载的
     * 实时信号；目标进程里由 libvmpreload.so 安装的处理者收到后，在进程内主动触发一次
     * 空指针写，从而以 native crash（SIGSEGV）结束进程。因为接收方是“自己杀自己”，
     * 所以不受 Android 的 kill 白名单 / oom_score_adj / 顽固子进程守护逻辑影响。
     *
     * @param pids 已知访客进程 pid；为 null 或空数组时退化为自动扫描 /proc 找访客进程
     * @return 成功投递指令的进程数；native 还会安排一次延迟 SIGKILL 兜底，
     *         把收到指令却没崩掉的进程一并收走
     */
    public static native int broadcastQuitNative(int[] pids);

    /**
     * 让当前进程立刻触发一次空指针写（native crash）。
     * 正常终止流程请用 {@link #broadcastQuitNative(int[])}。
     */
    public static native void crashCurrentProcessNative();

    /**
     * Java 侧的便捷包装：广播给给定的访客 pid 列表。
     *
     * <p>只投递、不阻塞、不抛异常：广播过程发生在 native 层，失败只会体现在返回值上；
     * 调用方（AMS/Binder 回调线程）不应该因为广播失败而中断自己的终止流程。
     */
    public static int broadcastQuit(int... pids) {
        if (!loaded) {
            Log.w(TAG, "broadcastQuit skipped: vmcore not loaded");
            return 0;
        }
        try {
            return broadcastQuitNative(pids);
        } catch (Throwable t) {
            Log.w(TAG, "broadcastQuit failed", t);
            return 0;
        }
    }

    /**
     * 广播给“当前已知的全部访客进程”：由 native 层扫描 /proc 自行判定。
     * 用于调用方手上没有权威 pid 列表的场景。
     */
    public static int broadcastQuitToAll() {
        return broadcastQuit();
    }
}