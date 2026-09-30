package xin.micro.blackbox.client.hook.proxies.dropbox;

import android.content.Context;
import android.os.IInterface;

import mirror.android.os.ServiceManager;
import mirror.com.android.internal.os.IDropBoxManagerService;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ResultStaticMethodHook;
import xin.micro.blackbox.share.process.ProcessCore;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.dropbox.DropBoxManagerStub}.
 *
 * <p>Prevents a vapp from reading the system dropbox (crash/ANR logs leaking other apps).</p>
 */
public class DropBoxManagerStub extends BinderInvocationStub {

    public DropBoxManagerStub() {
        super(ServiceManager.getService.call(Context.DROPBOX_SERVICE));
    }

    @Override
    protected Object getWho() {
        return IDropBoxManagerService.Stub.asInterface.call(ServiceManager.getService.call(Context.DROPBOX_SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.DROPBOX_SERVICE);
        android.os.DropBoxManager dm = (android.os.DropBoxManager)
                ProcessCore.getInstance().getContext().getSystemService(Context.DROPBOX_SERVICE);
        try {
            mirror.android.os.DropBoxManager.mService.set(dm, (IInterface) proxyInvocation);
        } catch (Throwable e) {
            // ignore, the ServiceManager cache replacement is enough on some ROMs
        }
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new ResultStaticMethodHook("getNextEntry", null));
    }
}
