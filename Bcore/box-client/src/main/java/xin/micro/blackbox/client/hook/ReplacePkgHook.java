package xin.micro.blackbox.client.hook;

import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/** 仅当真的改写了包名才认领（callQuietly 问真实服务）；未改写返回 null 让 native 转发。 */
public final class ReplacePkgHook extends BinderMethodHook {
    // mode: FIRST=第一个装着的包名, LAST=最后一个 String。
    public static final int FIRST = 1;

    public static final int LAST = 2;

    private final String service;
    private final String methodName;
    private final int mode;
    // beforeHook/returnsNullResult 在 native 分发里同线程调用。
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
