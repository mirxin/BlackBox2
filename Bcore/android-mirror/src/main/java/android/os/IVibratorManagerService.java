package mirror.android.os;

import android.os.IBinder;
import android.os.IInterface;

import mirror.MethodParams;
import mirror.RefClass;
import mirror.RefStaticMethod;

/**
 * Android 12 (API 31) 起 {@code VibratorService} 被 {@code VibratorManagerService} 取代，
 * 服务名也从 {@code "vibrator"} 变成 {@code Context.VIBRATOR_MANAGER_SERVICE}。
 *
 * <p>本项目的 {@code VibratorStub} 从 {@code Build.VERSION_CODES.S} 起就不再注册，
 * 于是 S+ 上访客的振动调用完全没人接管：{@code opPkg} 是访客包名、{@code uid} 是宿主 uid，
 * 系统按 (uid, opPkg) 查 appops 时对不上，{@code VIBRATE} 权限判定失败 —— 访客里
 * 「点一下有触感反馈」的功能静默失效，部分 ROM 上还会抛
 * {@code SecurityException: Package <guest> does not belong to uid <host>}。</p>
 */
public class IVibratorManagerService {
    public static Class<?> TYPE = RefClass.load(IVibratorManagerService.class,
            "android.os.IVibratorManagerService");

    public static final class Stub {
        public static Class<?> TYPE = RefClass.load(Stub.class,
                "android.os.IVibratorManagerService$Stub");

        @MethodParams({IBinder.class})
        public static RefStaticMethod<IInterface> asInterface;
    }
}
