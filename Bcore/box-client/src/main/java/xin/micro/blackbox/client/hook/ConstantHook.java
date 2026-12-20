package xin.micro.blackbox.client.hook.proxies;

import xin.micro.blackbox.client.hook.BinderMethodHook;

/**
 * 固定返回值的 hook，供各服务 stub 共用。
 *
 * <p>以前每个 stub 都复制一份同样的内部类；这里收口成一份，语义不变：
 * {@code beforeHook} 直接返回构造时给的 {@code result}，{@code returnsNullResult()}
 * 由 {@code interceptNull} 决定（返回 null 的 void 方法 / 「正确答案就是 null」的方法要把它置 true，
 * 否则 native 会把原始事务再转发一遍）。</p>
 */
public final class ConstantHook extends BinderMethodHook {
    private final Object result;
    private final boolean interceptNull;

    public ConstantHook(Object result) {
        this(result, false);
    }

    public ConstantHook(Object result, boolean interceptNull) {
        this.result = result;
        this.interceptNull = interceptNull;
    }

    @Override
    protected Object beforeHook(Object[] args) {
        return result;
    }

    @Override
    protected boolean returnsNullResult() {
        return interceptNull;
    }
}
