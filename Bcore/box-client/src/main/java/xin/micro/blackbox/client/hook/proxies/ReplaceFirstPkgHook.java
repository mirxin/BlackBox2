package xin.micro.blackbox.client.hook.proxies;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * 把第一个「装着的」包名参数换成宿主包名，再问真实服务；真实调用失败一律吞成 null。
 *
 * <p>调用方方法可能是 void 或返回可空对象，真实调用被 {@link NativeCalls#callQuietly} 吞成
 * null 时不能退化成「转发访客身份参数」（那会直接抛 SecurityException 把访客进程打死），
 * 所以一律截断。</p>
 */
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
