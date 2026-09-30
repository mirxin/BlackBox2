package xin.micro.blackbox.client.hook.base;

import java.lang.reflect.Method;

import xin.micro.blackbox.share.process.ProcessCore;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.base.ReplaceSpecPkgMethodProxy}.
 *
 * <p>Replaces the package name at a specific argument index with the host package. A negative index
 * counts from the end of the argument list.</p>
 */
public class ReplaceSpecPkgMethodHook extends StaticMethodHook {

    private final int mIndex;

    public ReplaceSpecPkgMethodHook(String name, int index) {
        super(name);
        this.mIndex = index;
    }

    @Override
    protected Object hook(Object who, Method method, Object[] args) throws Throwable {
        if (args != null) {
            int i = mIndex;
            if (i < 0) {
                i += args.length;
            }
            if (i >= 0 && i < args.length && args[i] instanceof String) {
                args[i] = ProcessCore.getInstance().getHostPackageName();
            }
        }
        return super.hook(who, method, args);
    }
}
