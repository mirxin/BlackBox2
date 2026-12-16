package xin.micro.blackbox.client.hook.proxies;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * 把最后一个 String（通常是 callingPackage）换成宿主包名，再问真实服务。
 *
 * <p>这些方法要么返回值是对象、要么是 void；改写过参数就必须认领，否则 native 会把原始事务
 * 再转发一遍（见 {@link BinderMethodHook} 契约）。真实服务抛出的异常原样上抛。</p>
 */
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
