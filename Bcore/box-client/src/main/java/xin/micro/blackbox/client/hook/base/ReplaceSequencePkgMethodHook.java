package xin.micro.blackbox.client.hook.base;

import java.lang.reflect.Method;

import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.base.ReplaceSequencePkgMethodProxy}.
 *
 * <p>Replaces the <b>n-th</b> installed-package argument with the host package before calling the
 * original implementation.</p>
 */
public class ReplaceSequencePkgMethodHook extends StaticMethodHook {

    private final int sequence;

    public ReplaceSequencePkgMethodHook(String name, int sequence) {
        super(name);
        this.sequence = sequence;
    }

    @Override
    protected Object hook(Object who, Method method, Object[] args) throws Throwable {
        MethodParameterUtils.replaceSequenceAppPkg(args, sequence);
        return super.hook(who, method, args);
    }
}
