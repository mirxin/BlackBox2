package xin.micro.blackbox.client.hook.base;

import java.lang.reflect.Method;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.base.ResultStaticMethodProxy}.
 *
 * <p>Always returns the configured result without touching the original implementation.</p>
 */
public class ResultStaticMethodHook extends StaticMethodHook {

    private final Object result;

    public ResultStaticMethodHook(String name, Object result) {
        super(name);
        this.result = result;
    }

    public Object getResult() {
        return result;
    }

    @Override
    protected Object hook(Object who, Method method, Object[] args) throws Throwable {
        return result;
    }
}
