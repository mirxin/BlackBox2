package xin.micro.blackbox.client.hook;

import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/** 改写最后一个 String 包名参数后 callUnchecked 问真实服务；返回 null 也截断。 */
public final class ReplaceLastPkgHook extends BinderMethodHook {
    private final String service;
    private final String method;

    public ReplaceLastPkgHook(String service, String method) {
        this.service = service;
        this.method = method;
    }

    @Override
    protected Object beforeHook(Object[] args) {
        MethodParameterUtils.replaceLastAppPkg(args);
        return NativeCalls.callUnchecked(service, method, args);
    }

    @Override
    protected boolean returnsNullResult() {
        return true;
    }
}
