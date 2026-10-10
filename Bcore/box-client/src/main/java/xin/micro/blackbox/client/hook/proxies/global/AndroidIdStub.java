package xin.micro.blackbox.client.hook.proxies.global;

import android.content.ContentResolver;
import android.util.Log;

import xin.micro.blackbox.client.hook.IInjectHook;
import xin.micro.blackbox.lsplant.HookCallback;
import xin.micro.blackbox.lsplant.HookHandle;

/**
 * Ported (and fixed) from the upstream snapshot's {@code service/AndroidIdProxy}.
 *
 * <p>The upstream proxy extended {@code ClassInvocationStub} with {@code getWho() == null}, so it
 * never installed anything; it also returned a <i>random</i> Android ID on every read. This version
 * hooks the real static read path - {@code android.provider.Settings$Secure.getString} and the
 * {@code getStringForUser} / {@code getLong} / {@code getInt} / {@code getFloat} siblings - through
 * BlackBox's lsplant bridge and answers with the stable per-app value from
 * {@link VirtualIdentity#androidId()}.</p>
 *
 * <p>Without this hook a virtual app reading {@code Settings.Secure.ANDROID_ID} receives the
 * <b>host's</b> Android ID (the value is not covered by the virtual settings store), which is both
 * a privacy leak and a cross-app correlation vector.</p>
 */
public class AndroidIdStub implements IInjectHook {

    private static final String TAG = "AndroidIdStub";
    private static final String SETTINGS_SECURE = "android.provider.Settings$Secure";
    private static final String ANDROID_ID_KEY = "android_id";

    private static volatile boolean sInstalled;

    @Override
    public void injectHook() {
        install();
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    public static void install() {
        if (sInstalled) {
            return;
        }
        synchronized (AndroidIdStub.class) {
            if (sInstalled) {
                return;
            }
            try {
                Class<?> secure = Class.forName(SETTINGS_SECURE);
                HookCallback callback = new AndroidIdCallback();
                int hooked = 0;
                hooked += bool(GlobalHookHelper.hookStatic(secure, "getString",
                        new Class<?>[]{ContentResolver.class, String.class}, callback));
                hooked += bool(GlobalHookHelper.hookStatic(secure, "getStringForUser",
                        new Class<?>[]{ContentResolver.class, String.class, int.class}, callback));
                hooked += bool(GlobalHookHelper.hookStatic(secure, "getLong",
                        new Class<?>[]{ContentResolver.class, String.class, long.class}, callback));
                hooked += bool(GlobalHookHelper.hookStatic(secure, "getInt",
                        new Class<?>[]{ContentResolver.class, String.class, int.class}, callback));
                hooked += bool(GlobalHookHelper.hookStatic(secure, "getFloat",
                        new Class<?>[]{ContentResolver.class, String.class, float.class}, callback));
                sInstalled = hooked > 0;
                Log.d(TAG, "installed AndroidId hooks: " + hooked);
            } catch (Throwable t) {
                Log.w(TAG, "install failed", t);
            }
        }
    }

    private static int bool(boolean value) {
        return value ? 1 : 0;
    }

    private static final class AndroidIdCallback implements HookCallback {
        @Override
        public Object onHooked(HookHandle handle, Object receiver, Object[] args) throws Throwable {
            if (isAndroidIdQuery(args)) {
                String methodName = handle.getTargetMethod().getName();
                if ("getLong".equals(methodName)) {
                    return VirtualIdentity.androidIdLong();
                }
                if ("getInt".equals(methodName)) {
                    return VirtualIdentity.androidIdInt();
                }
                if ("getFloat".equals(methodName)) {
                    return VirtualIdentity.androidIdFloat();
                }
                return VirtualIdentity.androidId();
            }
            return handle.invokeOriginal(receiver, args);
        }

        private boolean isAndroidIdQuery(Object[] args) {
            if (args == null) {
                return false;
            }
            for (Object arg : args) {
                if (ANDROID_ID_KEY.equals(arg)) {
                    return true;
                }
            }
            return false;
        }
    }
}
