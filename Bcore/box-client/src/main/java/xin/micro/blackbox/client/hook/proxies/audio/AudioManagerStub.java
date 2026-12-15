package xin.micro.blackbox.client.hook.proxies.audio;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.audio.AudioManagerStub}.
 *
 * <p>Volume / audio-focus service. Rewrites the calling package for every volume and focus
 * operation so a vapp cannot change the host's audio state as another package.</p>
 *
 * <p>旧代码里 {@code adjustVolume} / {@code adjustLocalOrRemoteStreamVolume} / {@code adjustMasterVolume}
 * / {@code setMasterVolume} / {@code isMicrophoneMutedForUser} / {@code setMicrophoneMuteForUser} /
 * {@code registerRemoteControlClient} 这些方法在 Android 16 的 {@code IAudioService.aidl} 中已不存在，
 * 按契约不登记（Android 16 里音量调整都走 {@code adjustStreamVolume} / {@code setStreamVolume}）。</p>
 */
public final class AudioManagerStub {
    private static final String TAG = "AudioManagerStub";
    /** AIDL 的 {@code DESCRIPTOR}。 */
    private static final String DESCRIPTOR = "android.media.IAudioService";
    /** ServiceManager 里的名字（{@code Context.AUDIO_SERVICE}）。 */
    private static final String SERVICE = "audio";

    private AudioManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; audio hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("adjustSuggestedStreamVolume",
                    new RewritePkgHook("adjustSuggestedStreamVolume"));
            hooks.put("adjustStreamVolume", new RewritePkgHook("adjustStreamVolume"));
            hooks.put("setStreamVolume", new RewritePkgHook("setStreamVolume"));

            // Ported from the upstream snapshot's AudioPermissionProxy: the microphone-mute state is a
            // device-global setting, so a virtual app must neither observe the host's state nor flip it
            // for the whole device. The mute argument is cleared and the queries answer "not muted".
            hooks.put("isMicrophoneMuted", new ConstantHook(Boolean.FALSE));
            hooks.put("setMicrophoneMute", new SetMicrophoneMuteHook());

            hooks.put("setRingerModeExternal", new RewritePkgHook("setRingerModeExternal"));
            hooks.put("setRingerModeInternal", new RewritePkgHook("setRingerModeInternal"));
            hooks.put("setMode", new RewritePkgHook("setMode"));
            hooks.put("avrcpSupportsAbsoluteVolume",
                    new RewritePkgHook("avrcpSupportsAbsoluteVolume"));
            hooks.put("abandonAudioFocus", new RewritePkgHook("abandonAudioFocus"));
            hooks.put("requestAudioFocus", new RewritePkgHook("requestAudioFocus"));
            hooks.put("setWiredDeviceConnectionState",
                    new RewritePkgHook("setWiredDeviceConnectionState"));
            hooks.put("setSpeakerphoneOn", new RewritePkgHook("setSpeakerphoneOn"));
            hooks.put("setBluetoothScoOn", new RewritePkgHook("setBluetoothScoOn"));
            hooks.put("stopBluetoothSco", new RewritePkgHook("stopBluetoothSco"));
            hooks.put("startBluetoothSco", new RewritePkgHook("startBluetoothSco"));
            hooks.put("disableSafeMediaVolume", new RewritePkgHook("disableSafeMediaVolume"));
            hooks.put("unregisterAudioFocusClient", new RewritePkgHook("unregisterAudioFocusClient"));

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register audio hooks", t);
        }
    }

    /** 截断型固定返回值。 */
    static final class ConstantHook extends BinderMethodHook {
        private final Object result;

        ConstantHook(Object result) {
            this.result = result;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            return result;
        }
    }

    /**
     * 旧 ReplaceLastPkgMethodHook：换最后一个 String 参数（callingPackage）后问真实服务。
     *
     * <p>这些方法全是 void：改写过就必须认领，否则 native 会把原始事务再转发一遍，等于
     * 音量/铃声操作被执行两次。用 ThreadLocal 记录「本次已代问」，让
     * {@link #returnsNullResult()} 返回 true。</p>
     */
    static final class RewritePkgHook extends BinderMethodHook {
        private final String methodName;
        private final ThreadLocal<Boolean> intercepted = new ThreadLocal<>();

        RewritePkgHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            intercepted.remove();
            if (MethodParameterUtils.replaceLastAppPkg(args) == null) {
                // 没有 String 参数可改：不认领，原样转发。
                return null;
            }
            final Object result = NativeCalls.callQuietly(SERVICE, methodName, args);
            if (result == null) {
                intercepted.set(Boolean.TRUE);
            }
            return result;
        }

        @Override
        protected boolean returnsNullResult() {
            final Boolean hit = intercepted.get();
            intercepted.remove();
            return Boolean.TRUE.equals(hit);
        }
    }

    /**
     * {@code setMicrophoneMute(boolean on, String callingPackage, int userId)}：把 on 清成 false
     * 并把 callingPackage 换成宿主包名后再问真实服务（与旧 StaticMethodHook 完全一致）。
     */
    static final class SetMicrophoneMuteHook extends BinderMethodHook {
        private static final String METHOD = "setMicrophoneMute";
        private final ThreadLocal<Boolean> intercepted = new ThreadLocal<>();

        @Override
        protected Object beforeHook(Object[] args) {
            intercepted.remove();
            if (args != null && args.length > 0 && args[0] instanceof Boolean) {
                args[0] = Boolean.FALSE;
            }
            MethodParameterUtils.replaceLastAppPkg(args);
            final Object result = NativeCalls.callQuietly(SERVICE, METHOD, args);
            if (result == null) {
                // void：已代问，必须认领。
                intercepted.set(Boolean.TRUE);
            }
            return result;
        }

        @Override
        protected boolean returnsNullResult() {
            final Boolean hit = intercepted.get();
            intercepted.remove();
            return Boolean.TRUE.equals(hit);
        }
    }
}
