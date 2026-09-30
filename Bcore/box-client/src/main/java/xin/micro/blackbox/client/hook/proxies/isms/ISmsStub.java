package xin.micro.blackbox.client.hook.proxies.isms;

import android.os.Build;

import mirror.android.os.ServiceManager;
import mirror.com.android.internal.telephony.ISms;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ReplaceCallingPkgMethodHook;
import xin.micro.blackbox.client.hook.base.ReplaceSpecPkgMethodHook;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.isms.ISmsStub}.
 *
 * <p>SMS service. Rewrites the calling package for both the legacy and the per-subscriber API
 * variants so a vapp cannot send/read SMS as another package.</p>
 */
public class ISmsStub extends BinderInvocationStub {

    private static final String SERVICE = "isms";

    public ISmsStub() {
        super(ServiceManager.getService.call(SERVICE));
    }

    @Override
    protected Object getWho() {
        return ISms.Stub.asInterface.call(ServiceManager.getService.call(SERVICE));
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
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
            addMethodHook(new ReplaceSpecPkgMethodHook("getAllMessagesFromIccEfForSubscriber", 1));
            addMethodHook(new ReplaceSpecPkgMethodHook("updateMessageOnIccEfForSubscriber", 1));
            addMethodHook(new ReplaceSpecPkgMethodHook("copyMessageToIccEfForSubscriber", 1));
            addMethodHook(new ReplaceSpecPkgMethodHook("sendDataForSubscriber", 1));
            addMethodHook(new ReplaceSpecPkgMethodHook("sendDataForSubscriberWithSelfPermissions", 1));
            addMethodHook(new ReplaceSpecPkgMethodHook("sendTextForSubscriber", 1));
            addMethodHook(new ReplaceSpecPkgMethodHook("sendTextForSubscriberWithSelfPermissions", 1));
            addMethodHook(new ReplaceSpecPkgMethodHook("sendMultipartTextForSubscriber", 1));
            addMethodHook(new ReplaceSpecPkgMethodHook("sendStoredText", 1));
            addMethodHook(new ReplaceSpecPkgMethodHook("sendStoredMultipartText", 1));
        } else if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.LOLLIPOP) {
            addMethodHook(new ReplaceCallingPkgMethodHook("getAllMessagesFromIccEf"));
            addMethodHook(new ReplaceSpecPkgMethodHook("getAllMessagesFromIccEfForSubscriber", 1));
            addMethodHook(new ReplaceCallingPkgMethodHook("updateMessageOnIccEf"));
            addMethodHook(new ReplaceSpecPkgMethodHook("updateMessageOnIccEfForSubscriber", 1));
            addMethodHook(new ReplaceCallingPkgMethodHook("copyMessageToIccEf"));
            addMethodHook(new ReplaceSpecPkgMethodHook("copyMessageToIccEfForSubscriber", 1));
            addMethodHook(new ReplaceCallingPkgMethodHook("sendData"));
            addMethodHook(new ReplaceSpecPkgMethodHook("sendDataForSubscriber", 1));
            addMethodHook(new ReplaceCallingPkgMethodHook("sendText"));
            addMethodHook(new ReplaceSpecPkgMethodHook("sendTextForSubscriber", 1));
            addMethodHook(new ReplaceCallingPkgMethodHook("sendMultipartText"));
            addMethodHook(new ReplaceSpecPkgMethodHook("sendMultipartTextForSubscriber", 1));
            addMethodHook(new ReplaceSpecPkgMethodHook("sendStoredText", 1));
            addMethodHook(new ReplaceSpecPkgMethodHook("sendStoredMultipartText", 1));
        } else if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.JELLY_BEAN_MR2) {
            addMethodHook(new ReplaceCallingPkgMethodHook("getAllMessagesFromIccEf"));
            addMethodHook(new ReplaceCallingPkgMethodHook("updateMessageOnIccEf"));
            addMethodHook(new ReplaceCallingPkgMethodHook("copyMessageToIccEf"));
            addMethodHook(new ReplaceCallingPkgMethodHook("sendData"));
            addMethodHook(new ReplaceCallingPkgMethodHook("sendText"));
            addMethodHook(new ReplaceCallingPkgMethodHook("sendMultipartText"));
        }
    }
}
