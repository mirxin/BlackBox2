package mirror.android.app;

import android.os.IInterface;

import mirror.RefClass;
import mirror.RefStaticMethod;
import mirror.RefStaticObject;

/**
 * Ported from VirtualBox {@code mirror.vbox.app.UriGrantsManager}.
 */
public class UriGrantsManager {
    public static RefStaticObject<Object> IUriGrantsManagerSingleton;
    public static Class<?> TYPE = RefClass.load(UriGrantsManager.class, "android.app.UriGrantsManager");
    public static RefStaticMethod<IInterface> getService;
}
