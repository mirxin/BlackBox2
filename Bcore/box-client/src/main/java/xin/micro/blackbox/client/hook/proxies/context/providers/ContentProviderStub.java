package xin.micro.blackbox.client.hook.proxies.context.providers;

import android.os.IInterface;

/**
 * Host-identity wrapper for real IContentProvider binders (real Binder shell, not reflect.Proxy,
 * which would abort under CheckJNI). wrap(IInterface, String) is called reflectively from
 * ActivityManagerStub, so its signature must stay.
 */
public final class ContentProviderStub {

    private ContentProviderStub() {
    }

    /** Returns null for null provider; returns the raw provider if wrapping fails. */
    public static IInterface wrap(IInterface provider, String hostPackageName) {
        return ProviderCallBridge.wrap(provider, hostPackageName, false);
    }

    public static boolean isWrapped(IInterface provider) {
        return ProviderCallBridge.isWrapped(provider);
    }
}
