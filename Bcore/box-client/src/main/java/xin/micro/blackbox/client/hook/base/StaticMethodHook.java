package xin.micro.blackbox.client.hook.base;

import java.lang.reflect.Method;

import xin.micro.blackbox.client.hook.MethodHook;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.base.StaticMethodProxy}.
 *
 * <p>A {@link MethodHook} that simply forwards to the original implementation. Subclasses only
 * need to override {@link #hook(Object, Method, Object[])} when they want to change behaviour.</p>
 */
public class StaticMethodHook extends MethodHook {

    private final String mMethodName;

    public StaticMethodHook(String name) {
        this.mMethodName = name;
    }

    @Override
    protected String getMethodName() {
        return mMethodName;
    }

    @Override
    protected Object hook(Object who, Method method, Object[] args) throws Throwable {
        return method.invoke(who, args);
    }
}
