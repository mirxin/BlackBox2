package xin.micro.blackbox.client.hook;

import xin.micro.blackbox.share.process.ProcessCore;

/**
 * native binder 拦截下的唯一 hook 基类。
 *
 * <p>{@code NativeBinderRegistry.Interface.dispatch} 在解码出参数后调用
 * {@link #beforeHook(Object[])}；返回<b>非 null</b> 表示「本地给出结果并结束这条事务」，
 * 返回 <b>null</b> 且 {@link #returnsNullResult()} 为 false 表示「不截断，交还 native 原样转发」。</p>
 *
 * <h3>没有 afterHook</h3>
 *
 * <p>native 拦截拿不到目标 binder，未认领时 {@code forward()} 送出的是调用方的原始 {@code Parcel}
 * （{@code dispatch} 里解码出的 {@code Object[]} 只是副本），所以「先取真实结果再加工」不能靠
 * 事后改写 reply —— 要在 {@code beforeHook} 里用 {@code NativeCalls.call*} 自己再问一次真实服务，
 * 拿真实结果后合并并作为本次事务的返回值直接返回。{@code binder_hook.c} 的同接口重入闸门保证
 * 那次嵌套调用直通系统服务、不递归。</p>
 */
public abstract class BinderMethodHook {
    protected Object beforeHook(Object[] args) {
        return null; // 非 null 将作为返回值直接返回并跳过 call ori
    }

    /**
     * {@code beforeHook} 返回 {@code null} 的<b>双重含义</b>问题。
     *
     * <p>约定是「返回非 null = 截断并直接返回该值，返回 null = 不拦截」，这对绝大多数
     * hook 都够用，但有些接口的「正确答案」本身就是 null（例如
     * {@code getSuspendedPackageAppExtras} 返回 null Bundle、{@code getSessionInfo} 返回
     * null）。这类 hook 以前只能放弃拦截，于是带着访客包名落到真实系统服务上抛
     * {@code SecurityException}。</p>
     *
     * <p>覆写本方法返回 {@code true}，即可让 {@code beforeHook} 的 null 也作为最终结果。
     * <b>注意</b>：对 {@code void} 返回类型的截断型 hook 必须返回 {@code true}，否则会被
     * 当成「不拦截」而原样转发。</p>
     */
    protected boolean returnsNullResult() {
        return false;
    }

    protected boolean isEnable() {
        return ProcessCore.getInstance().isVirtualProcess();
    }
}
