package xin.micro.blackbox.client.hook;

import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/** 改写第一个包名参数后 callUnchecked 问真实服务；returnsNullResult=true 认领改写（异常上抛）。 */
public final class ReplaceCallingPkgHook extends BinderMethodHook {
    private final String service;
    private final String method;

    public ReplaceCallingPkgHook(String service, String method) {
        this.service = service;
        this.method = method;
    }

    @Override
    protected Object beforeHook(Object[] args) {
        MethodParameterUtils.replaceFirstAppPkg(args);
        return NativeCalls.callUnchecked(service, method, args);
    }

    @Override
    protected boolean returnsNullResult() {
        return true;
    }
}
