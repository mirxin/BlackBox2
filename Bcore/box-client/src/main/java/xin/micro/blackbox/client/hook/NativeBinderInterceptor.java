package xin.micro.blackbox.client.hook;

import android.os.Parcel;
import android.util.Log;

import xin.micro.blackbox.client.VMCore;

/**
 * native binder 拦截在 Java 侧的唯一入口。
 *
 * <p>调用链：{@code libbinder} 的 {@code IPCThreadState::transact} 被 inline hook，入口是
 * {@code libvmcore.so} 的 {@code binder/binder_hook.c}。它在 native 侧只做两件便宜的事：
 * 解析 AIDL 事务头拿到接口描述符，再在登记表里查一次。命中才回调本类，把
 * {@code data} / {@code reply} 的真实 Parcel 指针包成 {@link Parcel} 对象交过来。</p>
 *
 * <p><b>为什么能在 native 侧就地把调用做完</b>：{@code IPCThreadState::transact} 在
 * {@code BpBinder::transact} 之下、{@code writeTransactionData} 之上，还没进 binder 驱动。
 * 在这里直接写好 reply 并返回 {@code NO_ERROR}，对调用方与「真的往返了一趟内核」完全等价，
 * 因此不需要回答「谁是真正的 IInterface」——这是能彻底不用
 * {@code java.lang.reflect.Proxy} 的原因。</p>
 *
 * <p><b>输入约束</b>：{@code argsOffset} 是 native 已算好的「第一个参数相对 data 起点的偏移」
 * （已跳过 strictModePolicy / workSourceUid / 协议标记 / 描述符）。本类不再自己找位置，
 * 避免 native 与 Java 各写一份「事务头长什么样」。</p>
 *
 * <p><b>线程</b>：可能在任何已 attach 到 ART 的线程上被调用（Java 业务线程、binder 线程）。
 * 实现必须是线程安全的，且不能做阻塞 I/O。</p>
 */
public final class NativeBinderInterceptor {
    private static final String TAG = "NativeBinderInterceptor";

    /**
     * 未认领这条事务：native 必须原样转发给真实 binder。
     */
    public static final int NOT_HANDLED = 0;
    /**
     * 已在本地处理完，reply 已写好：native 直接报成功，不再走驱动。
     */
    public static final int HANDLED = 1;

    private NativeBinderInterceptor() {
    }

    /**
     * 由 native 的 {@code binder_java.c} 通过 {@code CallStaticIntMethod} 调用。
     *
     * <p>签名必须与 {@code binder_java.c} 里缓存的 methodID 完全一致：</p>
     * <pre>(Ljava/lang/String;ILandroid/os/Parcel;Landroid/os/Parcel;I)I</pre>
     *
     * <p>任何异常都必须在本方法内部消化掉并返回 {@link #NOT_HANDLED}：native 侧确实能把
     * 逃逸的异常清掉再降级，但那样 reply 可能已被写了一半，转发出去就是一条损坏的事务。</p>
     */
    public static int onTransact(String descriptor, int code, Parcel data, Parcel reply,
                                 int argsOffset) {
        if (descriptor == null || data == null) {
            return NOT_HANDLED;
        }
        final NativeBinderRegistry.Interface target = NativeBinderRegistry.find(descriptor);
        if (target == null) {
            return NOT_HANDLED;
        }
        return target.dispatch(code, data, reply, argsOffset);
    }

    /**
     * 内部诊断用：当前登记了多少个接口。
     */
    public static int registeredInterfaceCount() {
        return NativeBinderRegistry.count();
    }

    /**
     * 诊断用：把 native 计数与登记数打成一行日志。排「为什么这条没被拦」时先用它。
     */
    public static void dumpStats() {
        long[] stats = VMCore.native_binderStats();
        if (stats == null || stats.length < 4) {
            Log.w(TAG, "binder intercept is not installed");
            return;
        }
        Log.i(TAG, "binder intercept stats: transacts=" + stats[0]
                + " parsed=" + stats[1]
                + " matched=" + stats[2]
                + " intercepted=" + stats[3]
                + " interfaces=" + NativeBinderRegistry.count());
    }
}
