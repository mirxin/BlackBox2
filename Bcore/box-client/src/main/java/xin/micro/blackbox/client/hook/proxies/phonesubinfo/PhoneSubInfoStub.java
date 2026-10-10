package xin.micro.blackbox.client.hook.proxies.phonesubinfo;

import java.lang.reflect.Method;

import mirror.android.os.ServiceManager;
import mirror.com.android.internal.telephony.IPhoneSubInfo;
import xin.micro.blackbox.client.config.DeviceConfig;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.MethodHook;
import xin.micro.blackbox.client.hook.base.ReplaceCallingPkgMethodHook;
import xin.micro.blackbox.client.hook.base.ReplaceLastPkgMethodHook;
import xin.micro.blackbox.client.hook.proxies.global.VirtualIdentity;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.phonesubinfo.PhoneSubInfoStub}.
 *
 * <p>Phone subscriber info. Rewrites the calling package so line numbers / subscriber ids are
 * reported for the host package. (VirtualBox's {@code VDeviceConfig}-based fake ids are not ported
 * because BlackBox has no device-config subsystem yet.)</p>
 */
public class PhoneSubInfoStub extends BinderInvocationStub {

    private static final String SERVICE = "iphonesubinfo";

    public PhoneSubInfoStub() {
        super(ServiceManager.getService.call(SERVICE));
    }

    @Override
    protected Object getWho() {
        return IPhoneSubInfo.Stub.asInterface.call(ServiceManager.getService.call(SERVICE));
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
        // Ported from VirtualBox phonesubinfo/MethodProxies (which fakes these from VDeviceConfig).
        // BlackBox has no device config, so - consistent with TelephonyManagerStub - the hardware
        // identifiers are blanked instead of forwarded to the real service.
        addMethodHook(new EmptyIdentifierMethodHook("getDeviceId"));
        addMethodHook(new EmptyIdentifierMethodHook("getDeviceIdForPhone"));
        addMethodHook(new EmptyIdentifierMethodHook("getDeviceIdForSubscriber"));
        addMethodHook(new EmptyIdentifierMethodHook("getImeiForSubscriber"));
        addMethodHook(new EmptyIdentifierMethodHook("getMeidForSlot"));
        addMethodHook(new EmptyIdentifierMethodHook("getIccSerialNumber", true));
        addMethodHook(new EmptyIdentifierMethodHook("getIccSerialNumberForSubscriber", true));
        addMethodHook(new ReplaceLastPkgMethodHook("getNaiForSubscriber"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getDeviceSvn"));
        addMethodHook(new ReplaceLastPkgMethodHook("getDeviceSvnUsingSubId"));
        // IMSI is a hardware identifier: forwarding it (even with a rewritten calling package)
        // exposes the host device's subscriber. Blank it, or use the configured fake.
        addMethodHook(new SubscriberIdMethodHook("getSubscriberId"));
        addMethodHook(new SubscriberIdMethodHook("getSubscriberIdForSubscriber"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getGroupIdLevel1"));
        addMethodHook(new ReplaceLastPkgMethodHook("getGroupIdLevel1ForSubscriber"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getLine1AlphaTag"));
        addMethodHook(new ReplaceLastPkgMethodHook("getLine1AlphaTagForSubscriber"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getMsisdn"));
        addMethodHook(new ReplaceLastPkgMethodHook("getMsisdnForSubscriber"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getVoiceMailNumber"));
        addMethodHook(new ReplaceLastPkgMethodHook("getVoiceMailNumberForSubscriber"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getVoiceMailAlphaTag"));
        addMethodHook(new ReplaceLastPkgMethodHook("getVoiceMailAlphaTagForSubscriber"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getLine1Number"));
        addMethodHook(new ReplaceLastPkgMethodHook("getLine1NumberForSubscriber"));
    }

    private static final class SubscriberIdMethodHook extends MethodHook {
        private final String mName;

        private SubscriberIdMethodHook(String name) {
            this.mName = name;
        }

        @Override
        protected String getMethodName() {
            return mName;
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            String fake = VirtualIdentity.subscriberIdOrNull();
            return fake != null ? fake : "";
        }
    }

    private static final class EmptyIdentifierMethodHook extends MethodHook {
        private final String mName;
        private final boolean mIccId;

        private EmptyIdentifierMethodHook(String name) {
            this(name, false);
        }

        private EmptyIdentifierMethodHook(String name, boolean iccId) {
            this.mName = name;
            this.mIccId = iccId;
        }

        @Override
        protected String getMethodName() {
            return mName;
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            // Ported shape from VirtualBox phonesubinfo/MethodProxies: use the configured fake when
            // available, otherwise keep BlackBox's blank answer.
            DeviceConfig config = DeviceConfig.get();
            if (mIccId) {
                if (config.hasIccId()) {
                    return config.iccId;
                }
            } else if (config.hasDeviceId()) {
                return config.deviceId;
            }
            return "";
        }
    }
}
