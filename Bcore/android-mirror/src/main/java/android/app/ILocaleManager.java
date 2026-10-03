package mirror.android.app;

import android.os.IBinder;
import android.os.IInterface;

import mirror.MethodParams;
import mirror.RefClass;
import mirror.RefStaticMethod;

/**
 * Android 13 (API 33) 引入的 per-app locale 服务。
 * <p>
 * vapp 以宿主 uid 运行，但 {@code LocaleManager} 会把 vapp 自己的包名传给系统，
 * {@code LocaleManagerService} 用 (callingUid == 目标包 uid) 判断“是否为应用自己”，
 * 不匹配就会要求 {@code CHANGE_CONFIGURATION} 权限并抛 {@code SecurityException}。
 */
public class ILocaleManager {
    public static Class<?> TYPE = RefClass.load(ILocaleManager.class, "android.app.ILocaleManager");

    public static class Stub {
        public static Class<?> TYPE = RefClass.load(Stub.class, "android.app.ILocaleManager$Stub");
        @MethodParams({IBinder.class})
        public static RefStaticMethod<IInterface> asInterface;
    }
}
