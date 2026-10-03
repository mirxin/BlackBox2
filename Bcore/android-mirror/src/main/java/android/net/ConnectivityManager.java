package mirror.android.net;

import android.os.IInterface;

import mirror.RefClass;
import mirror.RefObject;

/**
 * Mirror of {@code android.net.ConnectivityManager}.
 *
 * <p>Only used to reach the already cached {@code mService} reference so
 * {@code ConnectivityManagerStub} can re-point it at the hooked proxy, in the same way
 * {@code mirror.android.net.wifi.WifiManager} / {@code mirror.android.app.AlarmManager} are
 * used by their stubs. If the field is renamed by a future framework release,
 * {@link RefClass#load(Class, Class)} simply leaves it null and the callers skip the patch.</p>
 */
public class ConnectivityManager {
    public static Class<?> TYPE = RefClass.load(ConnectivityManager.class, android.net.ConnectivityManager.class);
    public static RefObject<IInterface> mService;
}
