package mirror.android.app;

import android.content.ComponentName;
import android.os.IBinder;

import mirror.MethodParams;
import mirror.RefClass;
import mirror.RefMethod;

/**
 * Android 16 (API 36, Baklava) 新增：
 * connected(ComponentName, IBinder, IBinderSession, boolean)
 *
 * IBinderSession 在旧 SDK 中不存在，用 Object 占位。
 */
public class IServiceConnectionBaklava {
    public static Class<?> TYPE = RefClass.load(IServiceConnectionBaklava.class, "android.app.IServiceConnection");

    @MethodParams({ComponentName.class, IBinder.class, Object.class, boolean.class})
    public static RefMethod<Void> connected;
}