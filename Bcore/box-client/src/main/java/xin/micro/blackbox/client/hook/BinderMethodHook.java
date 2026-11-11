package xin.micro.blackbox.client.hook;

import java.lang.reflect.Method;

import xin.micro.blackbox.share.process.ProcessCore;

public abstract class BinderMethodHook {
    protected Object beforeHook(Object[] args) {
        return null; //非null将作为返回值直接返回 并跳过call ori
    }

    protected Object afterHook(Object result) {
        return result; //可以修改结果
    }

    /**
     * Same as {@link #afterHook(Object)} but also receives the invoked {@link Method}; add
     * VirtualBox-style post-processing that needs the declared return type.
     */
    protected Object afterHook(Object result, Method method) {
        return afterHook(result);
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
     * <p>覆写本方法返回 {@code true}，即可让 {@code beforeHook} 的 null 也作为最终结果。</p>
     */
    protected boolean returnsNullResult() {
        return false;
    }

    protected boolean isEnable() {
        return ProcessCore.getInstance().isVirtualProcess();
    }
}
