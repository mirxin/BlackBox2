package xin.micro.blackbox.client.hook.proxies.clipboard;

import android.content.Context;
import android.os.Build;
import android.os.IBinder;
import android.os.IInterface;

import mirror.android.content.ClipboardManager;
import mirror.android.content.ClipboardManagerOreo;
import mirror.android.content.IClipboard;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ReplaceLastPkgMethodHook;
import xin.micro.blackbox.share.process.ProcessCore;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.clipboard.ClipBoardStub}.
 *
 * <p>Isolates the clipboard per virtual app by rewriting the calling package to the host package,
 * so a vapp can never observe the host clipboard through the system service.</p>
 */
public class ClipBoardStub extends BinderInvocationStub {

    private static final IBinder sBinder = ServiceManager.getService.call(Context.CLIPBOARD_SERVICE);

    public ClipBoardStub() {
        super(sBinder);
    }

    private static IInterface getInterface() {
        // android < 26
        if (ClipboardManager.getService != null) {
            return ClipboardManager.getService.call();
        } else if (ClipboardManagerOreo.mService != null) {
            android.content.ClipboardManager cm = (android.content.ClipboardManager)
                    ProcessCore.getInstance().getContext().getSystemService(Context.CLIPBOARD_SERVICE);
            return ClipboardManagerOreo.mService.get(cm);
        } else if (ClipboardManagerOreo.sService != null) {
            // samsung
            return ClipboardManagerOreo.sService.get();
        }
        return null;
    }

    @Override
    protected Object getWho() {
        IInterface iInterface = getInterface();
        if (iInterface == null && sBinder != null && IClipboard.Stub.asInterface != null) {
            iInterface = IClipboard.Stub.asInterface.call(sBinder);
        }
        return iInterface;
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.CLIPBOARD_SERVICE);
        if (ClipboardManagerOreo.mService != null) {
            android.content.ClipboardManager cm = (android.content.ClipboardManager)
                    ProcessCore.getInstance().getContext().getSystemService(Context.CLIPBOARD_SERVICE);
            ClipboardManagerOreo.mService.set(cm, (IInterface) proxyInvocation);
        } else if (ClipboardManagerOreo.sService != null) {
            // samsung 8.0
            ClipboardManagerOreo.sService.set((IInterface) proxyInvocation);
        }
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new ReplaceLastPkgMethodHook("getPrimaryClip"));
        if (Build.VERSION.SDK_INT > Build.VERSION_CODES.JELLY_BEAN_MR1) {
            addMethodHook(new ReplaceLastPkgMethodHook("setPrimaryClip"));
            addMethodHook(new ReplaceLastPkgMethodHook("getPrimaryClipDescription"));
            addMethodHook(new ReplaceLastPkgMethodHook("hasPrimaryClip"));
            addMethodHook(new ReplaceLastPkgMethodHook("addPrimaryClipChangedListener"));
            addMethodHook(new ReplaceLastPkgMethodHook("removePrimaryClipChangedListener"));
            addMethodHook(new ReplaceLastPkgMethodHook("hasClipboardText"));
        }
    }
}
