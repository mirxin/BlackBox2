package xin.micro.blackbox.client.hook.proxies.telephony;

import android.content.Context;
import android.os.IBinder;

import java.lang.reflect.Method;

import mirror.android.os.ServiceManager;
import mirror.com.android.internal.telephony.ITelephony;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.MethodHook;
import xin.micro.blackbox.client.hook.base.ReplaceCallingPkgMethodHook;
import xin.micro.blackbox.client.hook.base.ReplaceLastPkgMethodHook;
import xin.micro.blackbox.client.hook.base.ResultStaticMethodHook;
import xin.micro.blackbox.utils.compat.BuildCompat;

/**
 * Telephony service ({@code ITelephony}).
 *
 * <p>Original BlackBox stub only faked {@code getDeviceId}/{@code getImeiForSlot}/{@code
 * isUserDataEnabled}. Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.telephony.TelephonyStub}: the rest of the calling-package
 * rewrites that stop a vapp from querying another package's telephony state.</p>
 *
 * <p>VirtualBox's {@code VDeviceConfig}-based fake device ids and fake cell-location hooks are not
 * ported (BlackBox has no device-config / virtual-location subsystem); BlackBox's existing empty
 * device-id results are kept as they are strictly more private.</p>
 */
public class TelephonyManagerStub extends BinderInvocationStub {

    public TelephonyManagerStub() {
        super(ServiceManager.getService.call(Context.TELEPHONY_SERVICE));
    }

    @Override
    protected Object getWho() {
        IBinder telephony = ServiceManager.getService.call(Context.TELEPHONY_SERVICE);
        return ITelephony.Stub.asInterface.call(telephony);
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.TELEPHONY_SERVICE);
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();

        // Device identifiers: keep BlackBox's blank answers (VirtualBox would use VDeviceConfig).
        addMethodHook(new EmptyStringMethodHook("getDeviceId"));
        addMethodHook(new EmptyStringMethodHook("getImeiForSlot"));
        addMethodHook(new EmptyStringMethodHook("getMeidForSlot"));
        addMethodHook(new IsUserDataEnabled());

        // Phone number / display
        addMethodHook(new ReplaceLastPkgMethodHook("getLine1NumberForDisplay"));
        addMethodHook(new ReplaceLastPkgMethodHook("getLine1AlphaTagForDisplay"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getVoiceMailAlphaTagForSubscriber"));

        // Calls / SIM
        addMethodHook(new ReplaceCallingPkgMethodHook("call"));
        addMethodHook(new ReplaceLastPkgMethodHook("isSimPinEnabled"));

        // CDMA ERI
        addMethodHook(new ReplaceLastPkgMethodHook("getCdmaEriIconIndex"));
        addMethodHook(new ReplaceLastPkgMethodHook("getCdmaEriIconIndexForSubscriber"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getCdmaEriIconMode"));
        addMethodHook(new ReplaceLastPkgMethodHook("getCdmaEriIconModeForSubscriber"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getCdmaEriText"));
        addMethodHook(new ReplaceLastPkgMethodHook("getCdmaEriTextForSubscriber"));

        // Network type
        addMethodHook(new ReplaceLastPkgMethodHook("getNetworkTypeForSubscriber"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getDataNetworkType"));
        addMethodHook(new ReplaceLastPkgMethodHook("getDataNetworkTypeForSubscriber"));
        addMethodHook(new ReplaceLastPkgMethodHook("getVoiceNetworkTypeForSubscriber"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getLteOnCdmaMode"));
        addMethodHook(new ReplaceLastPkgMethodHook("getLteOnCdmaModeForSubscriber"));
        addMethodHook(new ReplaceLastPkgMethodHook("getCalculatedPreferredNetworkType"));
        addMethodHook(new ReplaceLastPkgMethodHook("getPcscfAddress"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getMergedSubscriberIds"));
        addMethodHook(new ReplaceLastPkgMethodHook("getRadioAccessFamily"));

        // Misc package-scoped queries
        addMethodHook(new ReplaceCallingPkgMethodHook("isVideoCallingEnabled"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getDeviceSoftwareVersionForSlot"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getServiceStateForSubscriber"));

        // Visual voicemail
        addMethodHook(new ReplaceCallingPkgMethodHook("getVisualVoicemailPackageName"));
        addMethodHook(new ReplaceCallingPkgMethodHook("enableVisualVoicemailSmsFilter"));
        addMethodHook(new ReplaceCallingPkgMethodHook("disableVisualVoicemailSmsFilter"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getVisualVoicemailSmsFilterSettings"));
        addMethodHook(new ReplaceCallingPkgMethodHook("sendVisualVoicemailSmsForSubscriber"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getVoiceActivationState"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getDataActivationState"));
        addMethodHook(new ReplaceCallingPkgMethodHook("sendDialerSpecialCode"));

        if (BuildCompat.isOreo()) {
            addMethodHook(new ReplaceCallingPkgMethodHook("setVoicemailVibrationEnabled"));
            addMethodHook(new ReplaceCallingPkgMethodHook("setVoicemailRingtoneUri"));
        }

        // Call state
        addMethodHook(new ReplaceCallingPkgMethodHook("isOffhook"));
        addMethodHook(new ReplaceLastPkgMethodHook("isOffhookForSubscriber"));
        addMethodHook(new ReplaceCallingPkgMethodHook("isRinging"));
        addMethodHook(new ReplaceLastPkgMethodHook("isRingingForSubscriber"));
        addMethodHook(new ReplaceCallingPkgMethodHook("isIdle"));
        addMethodHook(new ReplaceLastPkgMethodHook("isIdleForSubscriber"));
        addMethodHook(new ReplaceCallingPkgMethodHook("isRadioOn"));
        addMethodHook(new ReplaceLastPkgMethodHook("isRadioOnForSubscriber"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getClientRequestStats"));

        // systemApi that needs privileged permissions
        addMethodHook(new ResultStaticMethodHook("getVisualVoicemailSettings", null));
        addMethodHook(new ResultStaticMethodHook("setDataEnabled", 0));
        addMethodHook(new ResultStaticMethodHook("getDataEnabled", false));
    }

    private static final class EmptyStringMethodHook extends MethodHook {
        private final String mName;

        private EmptyStringMethodHook(String name) {
            this.mName = name;
        }

        @Override
        protected String getMethodName() {
            return mName;
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            return "";
        }
    }

    private static final class IsUserDataEnabled extends MethodHook {
        @Override
        protected String getMethodName() {
            return "isUserDataEnabled";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            return true;
        }
    }
}
