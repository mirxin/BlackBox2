package xin.micro.blackbox.client.hook.proxies.context.providers;

import android.os.Binder;
import android.os.Bundle;
import android.os.IBinder;
import android.os.Parcel;
import android.os.Parcelable;
import android.os.RemoteException;
import android.util.Log;

import java.lang.reflect.Constructor;
import java.lang.reflect.Field;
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
 * {@code ContentProviderNative.asInterface()} 得到的 {@code ContentProviderProxy}
 * 发出的 {@code call} 事务会回到本对象，再交给 {@link SettingsProviderStub#invoke} 处理，
 * 其余事务原样转发给系统 provider。</p>
 *
 * <p>参数/返回值编码与 framework 的 {@code ContentProviderProxy}/{@code ContentProviderNative}
 * 保持一致。Android 16 已经删除了 {@code android.content.IContentProvider$Stub}，
 * 事务号改从 {@code IContentProvider.CALL_TRANSACTION} 读取；解析后会校验是否恰好读完
 * 全部数据，任何不一致都退化成纯转发，绝不影响正常的内容提供者访问。</p>
 */
final class ProviderCallBridge extends Binder {
    private static final String TAG = "ProviderCallBridge";
    private static final String INTERFACE_NAME = "android.content.IContentProvider";
    private static final String ATTRIBUTION_SOURCE = "android.content.AttributionSource";

    /**
     * IContentProvider.call 的事务号。AOSP 里 ContentProviderNative 一直把它定义为
     * {@code IBinder.FIRST_CALL_TRANSACTION + 20}，任何版本都取不到常量时用这个值兜底。
     */
    private static final int FALLBACK_CALL_TRANSACTION = IBinder.FIRST_CALL_TRANSACTION + 20;

    private static Method callMethod;
    private static int cachedCallCode = -1;
    private static Constructor<?> attributionSourceCtor;
    private static Object attributionSourceStateCreator;
    private static int decodeFailures;

    private final IBinder target;
    private final ClassInvocationStub stub;
    private final String descriptor;
    private final int callCode;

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

    private ProviderCallBridge(IBinder target, ClassInvocationStub stub) {
        this.target = target;
        this.stub = stub;
        descriptor = INTERFACE_NAME;
        callCode = callTransaction();
    }

    /**
     * 不同 Android 版本上 IContentProvider 常量的位置不一样：早期由 AIDL 生成的
     * {@code IContentProvider$Stub} 内部有 TRANSACTION_call，而 Android 16 的 framework
     * 里已经没有这个内部类（ClassNotFoundException），但接口本身仍保留了公开的
     * CALL_TRANSACTION 字段（实测值为 21）。
     */
    private static int callTransaction() {
        if (cachedCallCode != -1) {
            return cachedCallCode;
        }
        int code = FALLBACK_CALL_TRANSACTION;
        try {
            Class<?> iface = Class.forName(INTERFACE_NAME);
            Field field = iface.getField("CALL_TRANSACTION");
            code = field.getInt(null);
        } catch (Throwable ignored) {
            try {
                Class<?> stubClass = Class.forName(INTERFACE_NAME + "$Stub");
                code = stubClass.getField("TRANSACTION_call").getInt(null);
            } catch (Throwable ignoredAgain) {
                Log.d(TAG, "CALL_TRANSACTION not reachable, use constant " + code);
            }
        }
        cachedCallCode = code;
        return code;
    }

    private static Method callMethod() throws Exception {
        Method method = callMethod;
        if (method == null) {
            Method wireMethod = null;
            Method fallback = null;
            for (Method candidate : Class.forName(INTERFACE_NAME).getMethods()) {
                if (!"call".equals(candidate.getName())) {
                    continue;
                }
                Class<?>[] types = candidate.getParameterTypes();
                if (types.length == 0) {
                    continue;
                }
                // 真正走 binder 的版本首参是 AttributionSource（Android 12+ 引入），
                // 首参为 String 的是本地便捷重载，参数编码和事务里的并不一致，不能拿来解码。
                if (!String.class.equals(types[0])) {
                    if (wireMethod == null
                            || types.length > wireMethod.getParameterTypes().length) {
                        wireMethod = candidate;
                    }
                } else if (fallback == null) {
                    fallback = candidate;
                }
            }
            method = wireMethod != null ? wireMethod : fallback;
            if (method == null) {
                throw new NoSuchMethodException(INTERFACE_NAME + ".call");
            }
            callMethod = method;
        }
        return method;
    }

    @Override
    protected boolean onTransact(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
        if (code == callCode && data != null) {
            int start = data.dataPosition();
            try {
                Method method = callMethod();
                // 不同版本的 ContentProviderNative/ContentProviderProxy 对 Parcelable 和 Bundle
                // 可能用直接 writeToParcel/writeBundle，也可能用 writeTypedObject 的 presence 位，
                // 两者互相独立。四种组合都试一遍，必须恰好读完才算有效。
                for (int variant = 0; variant < 4; variant++) {
                    boolean typedObjectStyle = (variant & 1) != 0;
                    boolean bundleTypedStyle = (variant & 2) != 0;
                    data.setDataPosition(start);
                    data.enforceInterface(descriptor);
                    Object[] args = readArgs(data, method, typedObjectStyle, bundleTypedStyle);
                    if (data.dataPosition() != data.dataSize()) {
                        continue;
                    }
                    Object result = stub.invoke(null, method, args);
                    if (reply != null) {
                        reply.writeNoException();
                        writeResult(reply, result, bundleTypedStyle);
                    }
                    return true;
                }
                Log.w(TAG, "unrecognized call payload, forward to system provider");
            } catch (Throwable t) {
                Throwable cause = t.getCause() != null ? t.getCause() : t;
                if (decodeFailures < 5) {
                    decodeFailures++;
                    Log.w(TAG, "decode call failed, forward to system provider: " + cause);
                }
            }
            data.setDataPosition(start);
        }
        if (data != null) {
            data.setDataPosition(0);
        }
        return target.transact(code, data, reply, flags);
    }

    private Object[] readArgs(Parcel data, Method method, boolean typedObjectStyle,
                             boolean bundleTypedStyle) throws Exception {
        Class<?>[] types = method.getParameterTypes();
        Object[] args = new Object[types.length];
        for (int i = 0; i < types.length; i++) {
            args[i] = readValue(data, types[i], typedObjectStyle, bundleTypedStyle);
        }
        return args;
    }

    private Object readValue(Parcel data, Class<?> type, boolean typedObjectStyle,
                             boolean bundleTypedStyle) throws Exception {
        if (type == String.class) {
            return data.readString();
        }
        if (type == Bundle.class) {
            if (bundleTypedStyle && data.readInt() == 0) {
                return null;
            }
            // Android 16 的 ContentProviderNative/ContentProviderProxy 对 call 的 Bundle 参数
            // 直接调用 writeBundle()/readBundle()，没有 presence 位。
            return data.readBundle(getClass().getClassLoader());
        }
        if (type == IBinder.class) {
            return data.readStrongBinder();
        }
        if (ATTRIBUTION_SOURCE.equals(type.getName())) {
            return readAttributionSource(data, typedObjectStyle);
        }
        if (Parcelable.class.isAssignableFrom(type)) {
            if (typedObjectStyle && data.readInt() == 0) {
                return null;
            }
            Object creator = type.getField("CREATOR").get(null);
            // 通过公开的 Parcelable.Creator 接口调用，避免 CREATOR 的匿名实现类不可访问。
            Method createFromParcel = Parcelable.Creator.class.getMethod("createFromParcel", Parcel.class);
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
     * AttributionSource 的 CREATOR 会在 {@code AttributionSource(Parcel)} 里检查
     * {@code Binder.isDirectlyHandlingTransaction()}，只在真正跑过 native binder 事务时才为 true。
     * 本 bridge 是同进程的本地 Binder，{@code Binder.transact()} 直接回调 {@code onTransact()}，
     * 该检查必然失败并抛 SecurityException（"AttributionSource should be unparceled during a
     * binder transaction for proper verification."）。
     *
     * <p>因此这里先读 {@code AttributionSourceState}（AIDL 生成的 Parcelable，无该校验），
     * 再用 public 的 {@code AttributionSource(AttributionSourceState)} 构造，绕过校验。
     * 身份信息随后由 {@code SettingsProviderStub#replaceAttributionSource} 改写。</p>
     */
    private static Object readAttributionSource(Parcel data, boolean typedObjectStyle) throws Exception {
        if (typedObjectStyle && data.readInt() == 0) {
            return null;
        }
        if (attributionSourceCtor == null) {
            Class<?> sourceClass = Class.forName(ATTRIBUTION_SOURCE);
            Class<?> stateClass = Class.forName(ATTRIBUTION_SOURCE + "State");
            attributionSourceCtor = sourceClass.getConstructor(stateClass);
            attributionSourceStateCreator = stateClass.getField("CREATOR").get(null);
        }
        Method createFromParcel = Parcelable.Creator.class.getMethod("createFromParcel", Parcel.class);
        Object state = createFromParcel.invoke(attributionSourceStateCreator, data);
        return attributionSourceCtor.newInstance(state);
    }

    /**
     * ContentProviderProxy.call() 用 readBundle() 读取返回值，因此这里也必须直接写 Bundle。
     */
    private static void writeResult(Parcel reply, Object result, boolean bundleTypedStyle) {
        Bundle bundle = result instanceof Bundle ? (Bundle) result : null;
        if (bundleTypedStyle) {
            if (bundle == null) {
                reply.writeInt(0);
            } else {
                reply.writeInt(1);
                bundle.writeToParcel(reply, 0);
            }
        } else {
            reply.writeBundle(bundle);
        }
    }

    @Override
    public String toString() {
        return "ProviderCallBridge{" + target + "}";
    }
}
