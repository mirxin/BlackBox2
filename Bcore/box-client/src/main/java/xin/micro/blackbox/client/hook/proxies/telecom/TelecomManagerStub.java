package xin.micro.blackbox.client.hook.proxies.telecom;

import android.content.Context;

import mirror.android.os.ServiceManager;
import mirror.com.android.internal.telecom.ITelecomService;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ReplaceCallingPkgMethodHook;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.telecom.TelecomManagerStub}.
 *
 * <p>Telecom service. Rewrites the calling package for call/voicemail/phone-account queries.</p>
 */
public class TelecomManagerStub extends BinderInvocationStub {

    public TelecomManagerStub() {
        super(ServiceManager.getService.call(Context.TELECOM_SERVICE));
    }

    @Override
    protected Object getWho() {
        return ITelecomService.Stub.asInterface.call(ServiceManager.getService.call(Context.TELECOM_SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.TELECOM_SERVICE);
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new ReplaceCallingPkgMethodHook("showInCallScreen"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getDefaultOutgoingPhoneAccount"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getCallCapablePhoneAccounts"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getSelfManagedPhoneAccounts"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getPhoneAccountsSupportingScheme"));
        addMethodHook(new ReplaceCallingPkgMethodHook("isVoiceMailNumber"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getVoiceMailNumber"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getLine1Number"));
        addMethodHook(new ReplaceCallingPkgMethodHook("silenceRinger"));
        addMethodHook(new ReplaceCallingPkgMethodHook("isInCall"));
        addMethodHook(new ReplaceCallingPkgMethodHook("isInManagedCall"));
        addMethodHook(new ReplaceCallingPkgMethodHook("isRinging"));
        addMethodHook(new ReplaceCallingPkgMethodHook("acceptRingingCall"));
        addMethodHook(new ReplaceCallingPkgMethodHook("cancelMissedCallsNotification"));
        addMethodHook(new ReplaceCallingPkgMethodHook("handlePinMmi"));
        addMethodHook(new ReplaceCallingPkgMethodHook("handlePinMmiForPhoneAccount"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getAdnUriForPhoneAccount"));
        addMethodHook(new ReplaceCallingPkgMethodHook("isTtySupported"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getCurrentTtyMode"));
        addMethodHook(new ReplaceCallingPkgMethodHook("placeCall"));
    }
}
