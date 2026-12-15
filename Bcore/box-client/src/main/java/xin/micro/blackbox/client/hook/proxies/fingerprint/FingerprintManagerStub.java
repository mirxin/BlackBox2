package xin.micro.blackbox.client.hook.proxies.fingerprint;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * Fingerprint service ({@code fingerprint})，走 native binder 拦截。
 *
 * <p>Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.fingerprint.FingerprintManagerStub}. Rewrites the last
 * calling-package argument for detection/enrollment/authentication calls.</p>
 */
public final class FingerprintManagerStub {
    private static final String TAG = "FingerprintManagerStub";
    /** AIDL 的 {@code DESCRIPTOR}。 */
    private static final String DESCRIPTOR = "android.hardware.fingerprint.IFingerprintService";
    /** ServiceManager 里的名字（{@code Context.FINGERPRINT_SERVICE}）。 */
    private static final String SERVICE = "fingerprint";

    private FingerprintManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; fingerprint hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("isHardwareDetected", new ReplaceLastPkgHook("isHardwareDetected"));
            hooks.put("hasEnrolledFingerprints",
                    new ReplaceLastPkgHook("hasEnrolledFingerprints"));
            hooks.put("authenticate", new ReplaceLastPkgHook("authenticate"));
            hooks.put("cancelAuthentication", new ReplaceLastPkgHook("cancelAuthentication"));
            hooks.put("getEnrolledFingerprints", new ReplaceLastPkgHook("getEnrolledFingerprints"));
            hooks.put("getAuthenticatorId", new ReplaceLastPkgHook("getAuthenticatorId"));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register fingerprint hooks", t);
        }
    }

    /**
     * 把最后一个 String 参数（callingPackage / opPackageName）换成宿主包名后问真实服务。
     *
     * <p>始终认领：旧实现无论是否发生改写都会调真实服务，返回 null（例如 cancel* 这类 void
     * 方法）时必须靠 {@code returnsNullResult} 让 native 不重复转发原始参数。</p>
     */
    static final class ReplaceLastPkgHook extends BinderMethodHook {
        private final String method;

        ReplaceLastPkgHook(String method) {
            this.method = method;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceLastAppPkg(args);
            try {
                return NativeCalls.call(SERVICE, method, args);
            } catch (RuntimeException e) {
                throw e;
            } catch (Error e) {
                throw e;
            } catch (Throwable t) {
                throw new RuntimeException(t);
            }
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
