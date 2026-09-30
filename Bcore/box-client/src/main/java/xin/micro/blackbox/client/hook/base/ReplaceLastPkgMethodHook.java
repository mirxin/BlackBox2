package xin.micro.blackbox.client.hook.base;

import java.lang.reflect.Method;

import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.base.ReplaceLastPkgMethodProxy}.
 *
 * <p>Replaces the <b>last</b> installed-package argument with the host package before calling the
 * original implementation.</p>
 */
public class ReplaceLastPkgMethodHook extends StaticMethodHook {

    public ReplaceLastPkgMethodHook(String name) {
        super(name);
    }

    @Override
    protected Object hook(Object who, Method method, Object[] args) throws Throwable {
        MethodParameterUtils.replaceLastAppPkg(args);
        return super.hook(who, method, args);
    }
}
