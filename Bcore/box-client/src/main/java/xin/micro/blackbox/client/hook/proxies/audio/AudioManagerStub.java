package xin.micro.blackbox.client.hook.proxies.audio;

import android.content.Context;

import java.lang.reflect.Method;

import mirror.android.media.IAudioService;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ReplaceLastPkgMethodHook;
import xin.micro.blackbox.client.hook.base.ResultStaticMethodHook;
import xin.micro.blackbox.client.hook.base.StaticMethodHook;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.audio.AudioManagerStub}.
 *
 * <p>Volume / audio-focus service. Rewrites the calling package for every volume and focus
 * operation so a vapp cannot change the host's audio state as another package.</p>
 */
public class AudioManagerStub extends BinderInvocationStub {

    public AudioManagerStub() {
        super(ServiceManager.getService.call(Context.AUDIO_SERVICE));
    }

    @Override
    protected Object getWho() {
        return IAudioService.Stub.asInterface.call(ServiceManager.getService.call(Context.AUDIO_SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.AUDIO_SERVICE);
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new ReplaceLastPkgMethodHook("adjustVolume"));
        addMethodHook(new ReplaceLastPkgMethodHook("adjustLocalOrRemoteStreamVolume"));
        addMethodHook(new ReplaceLastPkgMethodHook("adjustSuggestedStreamVolume"));
        addMethodHook(new ReplaceLastPkgMethodHook("adjustStreamVolume"));
        addMethodHook(new ReplaceLastPkgMethodHook("adjustMasterVolume"));
        addMethodHook(new ReplaceLastPkgMethodHook("setStreamVolume"));
        addMethodHook(new ReplaceLastPkgMethodHook("setMasterVolume"));
        // Ported from the upstream snapshot's AudioPermissionProxy: the microphone-mute state is a
        // device-global setting, so a virtual app must neither observe the host's state nor flip it
        // for the whole device. The mute argument is cleared and the queries answer "not muted".
        addMethodHook(new ResultStaticMethodHook("isMicrophoneMuted", false));
        addMethodHook(new ResultStaticMethodHook("isMicrophoneMutedForUser", false));
        addMethodHook(new StaticMethodHook("setMicrophoneMute") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                if (args != null && args.length > 0 && args[0] instanceof Boolean) {
                    args[0] = false;
                }
                MethodParameterUtils.replaceLastAppPkg(args);
                return super.hook(who, method, args);
            }
        });
        addMethodHook(new StaticMethodHook("setMicrophoneMuteForUser") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                if (args != null && args.length > 1 && args[1] instanceof Boolean) {
                    args[1] = false;
                }
                MethodParameterUtils.replaceLastAppPkg(args);
                return super.hook(who, method, args);
            }
        });
        addMethodHook(new ReplaceLastPkgMethodHook("setRingerModeExternal"));
        addMethodHook(new ReplaceLastPkgMethodHook("setRingerModeInternal"));
        addMethodHook(new ReplaceLastPkgMethodHook("setMode"));
        addMethodHook(new ReplaceLastPkgMethodHook("avrcpSupportsAbsoluteVolume"));
        addMethodHook(new ReplaceLastPkgMethodHook("abandonAudioFocus"));
        addMethodHook(new ReplaceLastPkgMethodHook("requestAudioFocus"));
        addMethodHook(new ReplaceLastPkgMethodHook("setWiredDeviceConnectionState"));
        addMethodHook(new ReplaceLastPkgMethodHook("setSpeakerphoneOn"));
        addMethodHook(new ReplaceLastPkgMethodHook("setBluetoothScoOn"));
        addMethodHook(new ReplaceLastPkgMethodHook("stopBluetoothSco"));
        addMethodHook(new ReplaceLastPkgMethodHook("startBluetoothSco"));
        addMethodHook(new ReplaceLastPkgMethodHook("disableSafeMediaVolume"));
        addMethodHook(new ReplaceLastPkgMethodHook("registerRemoteControlClient"));
        addMethodHook(new ReplaceLastPkgMethodHook("unregisterAudioFocusClient"));
    }
}
