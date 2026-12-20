package xin.micro.blackbox.client.hook;

import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/** 改写第一个包名参数后 callQuietly 问真实服务，失败吞成 null；必须截断以防转发访客身份参数。 */
public final class ReplaceFirstPkgHook extends BinderMethodHook {
    private final String service;
    private final String method;

    public ReplaceFirstPkgHook(String service, String method) {
        this.service = service;
        this.method = method;
    }

    @Override
    protected Object beforeHook(Object[] args) {
        MethodParameterUtils.replaceFirstAppPkg(args);
        return NativeCalls.callQuietly(service, method, args);
    }

    @Override
    protected boolean returnsNullResult() {
        return true;
    }
}
