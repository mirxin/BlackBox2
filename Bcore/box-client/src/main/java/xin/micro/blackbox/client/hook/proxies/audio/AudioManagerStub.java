package xin.micro.blackbox.client.hook.proxies.audio;

import android.content.Context;

import mirror.android.media.IAudioService;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ReplaceLastPkgMethodHook;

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
        addMethodHook(new ReplaceLastPkgMethodHook("setMicrophoneMute"));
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
