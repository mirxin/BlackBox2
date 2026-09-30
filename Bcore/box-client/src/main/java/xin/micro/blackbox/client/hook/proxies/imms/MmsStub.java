package xin.micro.blackbox.client.hook.proxies.imms;

import mirror.android.os.ServiceManager;
import mirror.com.android.internal.telephony.IMms;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ReplaceCallingPkgMethodHook;
import xin.micro.blackbox.client.hook.base.ReplaceSpecPkgMethodHook;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.imms.MmsStub}.
 *
 * <p>MMS service. Rewrites the calling package for sending/downloading and draft operations.</p>
 */
public class MmsStub extends BinderInvocationStub {

    private static final String SERVICE = "imms";

    public MmsStub() {
        super(ServiceManager.getService.call(SERVICE));
    }

    @Override
    protected Object getWho() {
        return IMms.Stub.asInterface.call(ServiceManager.getService.call(SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(SERVICE);
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new ReplaceSpecPkgMethodHook("sendMessage", 1));
        addMethodHook(new ReplaceSpecPkgMethodHook("downloadMessage", 1));
        addMethodHook(new ReplaceCallingPkgMethodHook("importTextMessage"));
        addMethodHook(new ReplaceCallingPkgMethodHook("importMultimediaMessage"));
        addMethodHook(new ReplaceCallingPkgMethodHook("deleteStoredMessage"));
        addMethodHook(new ReplaceCallingPkgMethodHook("deleteStoredConversation"));
        addMethodHook(new ReplaceCallingPkgMethodHook("updateStoredMessageStatus"));
        addMethodHook(new ReplaceCallingPkgMethodHook("archiveStoredConversation"));
        addMethodHook(new ReplaceCallingPkgMethodHook("addTextMessageDraft"));
        addMethodHook(new ReplaceCallingPkgMethodHook("addMultimediaMessageDraft"));
        addMethodHook(new ReplaceSpecPkgMethodHook("sendStoredMessage", 1));
        addMethodHook(new ReplaceCallingPkgMethodHook("setAutoPersisting"));
    }
}
