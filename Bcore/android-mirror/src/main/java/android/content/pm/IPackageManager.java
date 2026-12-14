package mirror.android.content.pm;

import android.os.IBinder;
import android.os.IInterface;

import mirror.MethodParams;
import mirror.RefClass;
import mirror.RefStaticMethod;

/**
 * {@code android.content.pm.IPackageManager} 的 mirror。
 *
 * <p>这是 @hide 接口，编译期不可见，而 native binder 拦截需要它的 {@code Class<?>} 做两件事：
 * 扫 {@code TRANSACTION_*} 常量建「事务号 → 方法名」表，以及用接口上的 {@code Method}
 * 当 {@code AidlParcelCodec} 的解码模板（见 {@code NativeBinderRegistry.Interface}）。</p>
 *
 * <p>{@code Stub.asInterface} 用来把真实 binder 还原成 dex 定义的
 * {@code IPackageManager$Stub$Proxy}：合并型 hook（列表类）需要它再调一次真实服务。
 * 那条调用会再次经过 {@code IPCThreadState::transact}，但同一描述符已在本线程的
 * 「正在处理」表里，native 侧会直通给系统 PMS —— 这正是「先取真实值再加工」的实现方式，
 * 不需要 afterHook。</p>
 */
public class IPackageManager {
    public static Class<?> TYPE = RefClass.load(IPackageManager.class, "android.content.pm.IPackageManager");

    public static class Stub {
        public static Class<?> TYPE = RefClass.load(Stub.class, "android.content.pm.IPackageManager$Stub");
        @MethodParams({IBinder.class})
        public static RefStaticMethod<IInterface> asInterface;
    }
}
