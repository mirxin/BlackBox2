package xin.micro.blackbox.client.hook.base;

import android.os.Process;

import java.lang.reflect.Method;

import xin.micro.blackbox.share.process.ProcessCore;

/**
 * Shared by the app-ops style services: rewrites an (uid, package) argument pair so the call is
 * attributed to the host. Ported from VirtualBox {@code appops.MethodProxies.replaceUidAndPackage}.
 */
public class ReplaceUidAndPackageMethodHook extends StaticMethodHook {

    private final int mPkgIndex;

    public ReplaceUidAndPackageMethodHook(String name, int pkgIndex) {
        super(name);
        this.mPkgIndex = pkgIndex;
    }

    @Override
    protected Object hook(Object who, Method method, Object[] args) throws Throwable {
        replaceUidAndPackage(args, mPkgIndex);
        return super.hook(who, method, args);
    }

    public static void replaceUidAndPackage(Object[] args, int pkgIndex) {
        if (args == null || pkgIndex < 0 || pkgIndex >= args.length) {
            return;
        }
        args[pkgIndex] = ProcessCore.getInstance().getHostPackageName();
        int uidIndex = pkgIndex - 1;
        if (uidIndex >= 0 && args[uidIndex] instanceof Integer) {
            args[uidIndex] = Process.myUid();
        }
    }
}
