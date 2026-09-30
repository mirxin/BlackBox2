package xin.micro.blackbox.client.hook.base;

import java.lang.reflect.Method;

import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.base.ReplaceCallingPkgMethodProxy}.
 *
 * <p>Replaces the <b>first</b> installed-package argument with the host package before calling the
 * original implementation.</p>
 */
public class ReplaceCallingPkgMethodHook extends StaticMethodHook {

    public ReplaceCallingPkgMethodHook(String name) {
        super(name);
    }

    @Override
    protected Object hook(Object who, Method method, Object[] args) throws Throwable {
        MethodParameterUtils.replaceFirstAppPkg(args);
        return super.hook(who, method, args);
    }
}
