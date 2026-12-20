package xin.micro.blackbox.client.hook.proxies;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * 把第一个「装着的」包名参数换成宿主包名，再问真实服务。
 *
 * <p>改写过参数就必须认领（{@code returnsNullResult() == true}），见
 * {@link BinderMethodHook} 契约。真实服务抛出的异常原样上抛。</p>
 */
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
