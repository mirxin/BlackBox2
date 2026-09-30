package xin.micro.blackbox.client.hook.base;

import java.lang.reflect.Method;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.base.ResultStaticMethodProxy}.
 *
 * <p>Always returns the configured result without touching the original implementation.</p>
 */
public class ResultStaticMethodHook extends StaticMethodHook {

    private final Object mResult;

    public ResultStaticMethodHook(String name, Object result) {
        super(name);
        this.mResult = result;
    }

    public Object getResult() {
        return mResult;
    }

    @Override
    protected Object hook(Object who, Method method, Object[] args) throws Throwable {
        return mResult;
    }
}
