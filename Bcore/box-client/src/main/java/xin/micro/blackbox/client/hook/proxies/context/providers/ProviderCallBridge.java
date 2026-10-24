package xin.micro.blackbox.client.hook.proxies.context.providers;

import android.os.Binder;
import android.os.Bundle;
import android.os.IBinder;
import android.os.Parcel;
import android.os.Parcelable;
import android.os.RemoteException;
import android.util.Log;

import java.lang.reflect.Method;

import xin.micro.blackbox.client.hook.ClassInvocationStub;

/**
 * IContentProvider 的 binder 级外壳，只接管 {@code call} 事务。
 *
 * <p>背景：{@code ContentProviderHolder} 会被 {@code Parcel.writeStrongInterface} 序列化，
 * 里面只能放下一个 {@code IBinder}。之前 {@link SettingsProviderStub} 返回的是
 * {@code java.lang.reflect.Proxy}，在同一进程内直接调用时没问题；一旦 ActivityManager
 * 改成真实的 {@code Stub$Proxy}（见 {@code InvocationBridgeBinder}），返回值必须先经过
 * Parcel，Java 层的 Proxy 就只剩底层真实 provider 的 binder 了，settings 的虚拟读写
 * 逻辑也就丢了。</p>
 *
 * <p>因此这里把 {@code asBinder()} 换成一个真正的 {@code Binder}：访客端
 * {@code IContentProvider.Stub.asInterface()} 会得到普通的 {@code Stub$Proxy}，所有
 * {@code call} 事务回到本对象，再交给 {@link SettingsProviderStub#invoke} 处理，
 * 其余事务原样转发给系统 provider。</p>
 *
 * <p>参数/返回值编码与 AIDL 生成的代码保持一致（{@code writeTypedObject}：presence int +
 * writeToParcel）。解析后会校验是否恰好读完全部数据，任何不一致都退化成纯转发，绝不
 * 因为编码差异影响正常的内容提供者访问。</p>
 */
final class ProviderCallBridge extends Binder {
    private static final String TAG = "ProviderCallBridge";
    private static final String INTERFACE_NAME = "android.content.IContentProvider";

    private static Method sCallMethod;

    private final IBinder mTarget;
    private final ClassInvocationStub mStub;
    private final String mDescriptor;
    private final int mCallCode;

    static IBinder wrap(IBinder target, ClassInvocationStub stub) {
        if (target == null) {
            return null;
        }
        try {
            return new ProviderCallBridge(target, stub);
        } catch (Throwable t) {
            Log.w(TAG, "unable to wrap provider binder, fallback to raw binder", t);
            return target;
        }
    }

    private ProviderCallBridge(IBinder target, ClassInvocationStub stub) throws Exception {
        mTarget = target;
        mStub = stub;
        Class<?> stubClass = Class.forName(INTERFACE_NAME + "$Stub");
        mDescriptor = (String) stubClass.getField("DESCRIPTOR").get(null);
        mCallCode = stubClass.getField("TRANSACTION_call").getInt(null);
    }

    private static Method callMethod() throws Exception {
        Method method = sCallMethod;
        if (method == null) {
            Method fallback = null;
            for (Method candidate : Class.forName(INTERFACE_NAME).getMethods()) {
                if (!"call".equals(candidate.getName())) {
                    continue;
                }
                // AIDL 的 call 是 (调用方包名/AttributionSource, method, arg, extras) 四参；
                // 部分版本还留着一个三参的 Java 便捷重载，优先四参。
                if (candidate.getParameterTypes().length == 4) {
                    method = candidate;
                    break;
                }
                if (fallback == null) {
                    fallback = candidate;
                }
            }
            if (method == null) {
                method = fallback;
            }
            if (method == null) {
                throw new NoSuchMethodException(INTERFACE_NAME + ".call");
            }
            sCallMethod = method;
        }
        return method;
    }

    @Override
    protected boolean onTransact(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
        if (code == mCallCode && data != null) {
            int start = data.dataPosition();
            Object[] args = null;
            Method method = null;
            try {
                method = callMethod();
                data.enforceInterface(mDescriptor);
                args = readArgs(data, method);
                if (data.dataPosition() != data.dataSize()) {
                    // 参数编码与预期不同（例如不同 Android 版本的 Bundle 写法），不要冒险。
                    args = null;
                }
            } catch (Throwable t) {
                Log.w(TAG, "decode call failed", t);
                args = null;
            }
            if (args != null) {
                try {
                    Object result = mStub.invoke(null, method, args);
                    if (reply != null) {
                        reply.writeNoException();
                        writeBundle(reply, (Bundle) result);
                    }
                    return true;
                } catch (Throwable t) {
                    Log.w(TAG, "handle call failed", t);
                }
            }
            data.setDataPosition(start);
        }
        if (data != null) {
            data.setDataPosition(0);
        }
        return mTarget.transact(code, data, reply, flags);
    }

    private Object[] readArgs(Parcel data, Method method) throws Exception {
        Class<?>[] types = method.getParameterTypes();
        Object[] args = new Object[types.length];
        for (int i = 0; i < types.length; i++) {
            args[i] = readValue(data, types[i]);
        }
        return args;
    }

    private Object readValue(Parcel data, Class<?> type) throws Exception {
        if (type == String.class) {
            return data.readString();
        }
        if (type == Bundle.class) {
            return data.readInt() != 0 ? data.readBundle(getClass().getClassLoader()) : null;
        }
        if (type == IBinder.class) {
            return data.readStrongBinder();
        }
        if (Parcelable.class.isAssignableFrom(type)) {
            if (data.readInt() == 0) {
                return null;
            }
            Object creator = type.getField("CREATOR").get(null);
            Method createFromParcel = creator.getClass().getMethod("createFromParcel", Parcel.class);
            return createFromParcel.invoke(creator, data);
        }
        if (type.isInterface()) {
            IBinder binder = data.readStrongBinder();
            if (binder == null) {
                return null;
            }
            return Class.forName(type.getName() + "$Stub")
                    .getMethod("asInterface", IBinder.class)
                    .invoke(null, binder);
        }
        throw new IllegalArgumentException("unsupported call parameter: " + type.getName());
    }

    /**
     * 与 AIDL 的 {@code writeTypedObject(Bundle, 0)} 编码一致。
     */
    private static void writeBundle(Parcel reply, Bundle bundle) {
        if (bundle == null) {
            reply.writeInt(0);
        } else {
            reply.writeInt(1);
            bundle.writeToParcel(reply, 0);
        }
    }

    @Override
    public String toString() {
        return "ProviderCallBridge{" + mTarget + "}";
    }
}
