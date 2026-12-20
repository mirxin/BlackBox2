package xin.micro.blackbox.client.hook.proxies;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * 改写一个包名参数（第一个装着的 / 最后一个 String）后问真实服务，真实调用失败吞成 null。
 *
 * <p>与「总是调用真实服务」的 {@link ReplaceFirstPkgHook} 不同：这里只有在真的改写了参数
 * （找到了访客包名）时才认领事务；没改写就返回 null 让 native 按原参数转发。真实服务返回
 * null（可能是 void 也可能是「正确答案就是 null」）时，靠 {@code returnsNullResult()}
 * 告诉 native「已处理，不要重复转发」。</p>
 *
 * <p>{@code returnsNullResult()} 在 native 分发里与 {@code beforeHook} 同线程调用，所以
 * {@link #intercepted} 用 {@link ThreadLocal} 传递本次是否截断了 null。</p>
 */
public final class ReplacePkgHook extends BinderMethodHook {
    /**
     * 改写「第一个装着的」包名参数。
     */
    public static final int FIRST = 1;
    /**
     * 改写最后一个 String 参数。
     */
    public static final int LAST = 2;

    private final String service;
    private final String methodName;
    private final int mode;
    private final ThreadLocal<Boolean> intercepted = new ThreadLocal<>();

    public ReplacePkgHook(String service, String methodName, int mode) {
        this.service = service;
        this.methodName = methodName;
        this.mode = mode;
    }

    @Override
    protected Object beforeHook(Object[] args) {
        intercepted.remove();
        final boolean rewritten = mode == FIRST
                ? MethodParameterUtils.replaceFirstAppPkg(args) != null
                : MethodParameterUtils.replaceLastAppPkg(args) != null;
        if (!rewritten) {
            return null;
        }
        final Object result = NativeCalls.callQuietly(service, methodName, args);
        if (result == null) {
            intercepted.set(Boolean.TRUE);
        }
        return result;
    }

    @Override
    protected boolean returnsNullResult() {
        final Boolean hit = intercepted.get();
        intercepted.remove();
        return Boolean.TRUE.equals(hit);
    }
}
