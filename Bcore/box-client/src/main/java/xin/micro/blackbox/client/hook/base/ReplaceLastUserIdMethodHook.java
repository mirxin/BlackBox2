package xin.micro.blackbox.client.hook.base;

import java.lang.reflect.Method;

import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.base.ReplaceLastUserIdMethodProxy}.
 *
 * <p>Rewrites the last user-id argument that matches the virtual app uid before calling the
 * original implementation.</p>
 */
public class ReplaceLastUserIdMethodHook extends StaticMethodHook {

    public ReplaceLastUserIdMethodHook(String name) {
        super(name);
    }

    @Override
    protected Object hook(Object who, Method method, Object[] args) throws Throwable {
        MethodParameterUtils.replaceLastUserId(args);
        return super.hook(who, method, args);
    }
}
