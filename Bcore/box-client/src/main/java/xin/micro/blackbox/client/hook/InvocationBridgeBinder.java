package xin.micro.blackbox.client.hook;

import android.os.Binder;
import android.os.Bundle;
import android.os.IBinder;
import android.os.IInterface;
import android.os.Parcel;
import android.os.Parcelable;
import android.os.RemoteException;
import android.util.Log;

import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.lang.reflect.ParameterizedType;
import java.lang.reflect.Type;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * 把任意 AIDL 接口的 transaction 桥接回 {@link ClassInvocationStub} 的 Java 层 Hook。
 *
 * <p>为什么需要这个类：{@code java.lang.reflect.Proxy} 生成类的 ArtMethod 的
 * {@code dex_method_index} 来自接口所在的 dex，但 {@code ArtMethod::GetDexCache()}
 * 返回的却是 {@code java.lang.reflect.Proxy} 自己的 dex cache（core-oj）。
 * CheckJNI 校验返回值类型时用 {@code GetShorty()} 按错误的 dex 去索引，得到完全
 * 不相干的 shorty，于是直接 abort：</p>
 *
 * <pre>
 * JNI DETECTED ERROR IN APPLICATION: the return type of CallIntMethodV does not
 * match int android.app.IActivityManager.getLaunchedFromUid(android.os.IBinder)
 * </pre>
 *
 * <p>{@code PrettyMethod()} 内部会 {@code GetInterfaceMethodIfProxy()} 解包，所以
 * 打印出来的是正确的接口签名，看起来自相矛盾。只要把 reflect.Proxy 交给 native
 * 就一定会踩到，无法在 Java 层绕过。</p>
 *
 * <p>解决办法：暴露一个真正的 {@code Binder} 给
 * {@code IActivityManager.Stub.asInterface()}，由它生成 dex 定义的真实
 * {@code Stub$Proxy}（native 拿到的就是合法的 ArtMethod）。所有 transaction 先到
 * 本 Binder，命中了 Java Hook 就在本地解码参数、执行 Hook 并回写结果；没有命中
 * 就原样转发给真正的系统 binder。</p>
 */
public final class InvocationBridgeBinder extends Binder {
    private static final String TAG = "InvocationBridge";

    private final IBinder mTarget;
    private final ClassInvocationStub mStub;
    private final Class<?> mInterface;
    private final String mDescriptor;
    private final Map<Integer, String> mNames = new HashMap<>();
    private final Map<String, Method> mMethods = new HashMap<>();
    private final Map<Class<?>, Method> mAsInterface = new HashMap<>();

    public InvocationBridgeBinder(IBinder target, ClassInvocationStub stub, Object base) throws Exception {
        mTarget = target;
        mStub = stub;
        mInterface = findInterface(base.getClass());
        if (mInterface == null) {
            throw new IllegalArgumentException("no AIDL interface on " + base.getClass().getName());
        }
        Class<?> stubClass = Class.forName(mInterface.getName() + "$Stub");
        mDescriptor = findDescriptor(stubClass, mInterface);
        for (Field field : stubClass.getDeclaredFields()) {
            String fieldName = field.getName();
            if (!fieldName.startsWith("TRANSACTION_")) {
                continue;
            }
            field.setAccessible(true);
            mNames.put(field.getInt(null), lowerFirst(fieldName.substring("TRANSACTION_".length())));
        }
        for (Method method : mInterface.getMethods()) {
            if (!mMethods.containsKey(method.getName())) {
                mMethods.put(method.getName(), method);
            }
        }
    }

    public String getDescriptor() {
        return mDescriptor;
    }

    private static Class<?> findInterface(Class<?> clazz) {
        for (Class<?> candidate : clazz.getInterfaces()) {
            try {
                Class.forName(candidate.getName() + "$Stub");
                return candidate;
            } catch (Throwable ignored) {
                // not an AIDL interface, keep looking
            }
        }
        return null;
    }

    private static String findDescriptor(Class<?> stubClass, Class<?> interfaceClass) throws Exception {
        for (Class<?> owner : new Class<?>[]{stubClass, interfaceClass}) {
            try {
                return (String) owner.getField("DESCRIPTOR").get(null);
            } catch (Throwable ignored) {
                // try the next owner
            }
        }
        return interfaceClass.getName();
    }

    private static String lowerFirst(String name) {
        if (name.isEmpty()) {
            return name;
        }
        return Character.toLowerCase(name.charAt(0)) + name.substring(1);
    }

    @Override
    protected boolean onTransact(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
        String name = mNames.get(code);
        Method method = name == null ? null : mMethods.get(name);
        MethodHook hook = name == null ? null : mStub.getMethodHookFor(name);
        // 只有 Java 层注册过 Hook 的事务才需要在本地解码；其余一律原样转发。
        if (method == null || hook == null || !hook.isEnable() || data == null) {
            return forward(code, data, reply, flags);
        }
        Object[] args;
        try {
            data.enforceInterface(mDescriptor);
            args = decodeArgs(data, method);
        } catch (Throwable t) {
            // 参数解析失败时退化成纯转发：功能可能少一个 Hook，但绝不能因此崩溃。
            Log.w(TAG, "decode failed: " + name, t);
            return forward(code, data, reply, flags);
        }
        if (args == null) {
            Log.w(TAG, "arg encoding mismatch: " + name + ", fallback to forward");
            return forward(code, data, reply, flags);
        }
        try {
            Object result = mStub.invoke(null, method, args);
            if (reply != null) {
                reply.writeNoException();
                writeResult(reply, method, result);
            }
            return true;
        } catch (Throwable t) {
            Log.w(TAG, "hook failed: " + name, t);
            return forward(code, data, reply, flags);
        }
    }

    private boolean forward(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
        if (data != null) {
            data.setDataPosition(0);
        }
        return mTarget.transact(code, data, reply, flags);
    }

    /**
     * AIDL 事务会把所有参数一次写完，解析后必须正好读完；否则说明编码与预期不同。
     * 已知的差异点是 {@code Bundle}：AIDL 的 {@code writeTypedObject} 先写 presence
     * int 再写 Bundle，而手写代码可能直接 {@code writeBundle}。两种都试一次。
     */
    private Object[] decodeArgs(Parcel data, Method method) {
        int start = data.dataPosition();
        try {
            Object[] args = readArgs(data, method, false);
            if (data.dataPosition() == data.dataSize()) {
                return args;
            }
        } catch (Throwable ignored) {
            // 换一种编码再试
        }
        data.setDataPosition(start);
        try {
            Object[] args = readArgs(data, method, true);
            if (data.dataPosition() == data.dataSize()) {
                return args;
            }
        } catch (Throwable ignored) {
            // 两种都对不上，交给调用方降级转发
        }
        return null;
    }

    private Object[] readArgs(Parcel data, Method method, boolean rawBundle) throws Exception {
        Class<?>[] types = method.getParameterTypes();
        Object[] args = new Object[types.length];
        for (int i = 0; i < types.length; i++) {
            args[i] = readValue(data, types[i], rawBundle);
        }
        return args;
    }

    private Object readValue(Parcel data, Class<?> type, boolean rawBundle) throws Exception {
        if (type == int.class || type == Integer.class) {
            return data.readInt();
        }
        if (type == long.class || type == Long.class) {
            return data.readLong();
        }
        if (type == boolean.class || type == Boolean.class) {
            return data.readInt() != 0;
        }
        if (type == float.class || type == Float.class) {
            return data.readFloat();
        }
        if (type == double.class || type == Double.class) {
            return data.readDouble();
        }
        if (type == byte.class || type == Byte.class) {
            return data.readByte();
        }
        if (type == char.class || type == Character.class) {
            return (char) data.readInt();
        }
        if (type == short.class || type == Short.class) {
            return (short) data.readInt();
        }
        if (type == String.class) {
            return data.readString();
        }
        if (type == Bundle.class) {
            ClassLoader loader = getClass().getClassLoader();
            // AIDL 生成代码用 writeTypedObject(Bundle, 0)：先写 presence int 再写 Bundle。
            return rawBundle ? data.readBundle(loader)
                    : (data.readInt() != 0 ? data.readBundle(loader) : null);
        }
        if (type == IBinder.class) {
            return data.readStrongBinder();
        }
        if (List.class.isAssignableFrom(type)) {
            return data.readArrayList(getClass().getClassLoader());
        }
        if (Parcelable.class.isAssignableFrom(type)) {
            return readParcelable(data, type);
        }
        if (type.isArray()) {
            return readArray(data, type.getComponentType());
        }
        if (type.isInterface()) {
            IBinder binder = data.readStrongBinder();
            return asInterface(type, binder);
        }
        throw new IllegalArgumentException("unsupported parameter type: " + type.getName());
    }

    private Object readArray(Parcel data, Class<?> component) throws Exception {
        if (component == String.class) {
            return data.createStringArray();
        }
        if (component == int.class) {
            return data.createIntArray();
        }
        if (component == long.class) {
            return data.createLongArray();
        }
        if (component == byte.class) {
            return data.createByteArray();
        }
        if (component == boolean.class) {
            return data.createBooleanArray();
        }
        if (component == char.class) {
            return data.createCharArray();
        }
        if (component == float.class) {
            return data.createFloatArray();
        }
        if (component == double.class) {
            return data.createDoubleArray();
        }
        if (Parcelable.class.isAssignableFrom(component)) {
            Object creator = component.getField("CREATOR").get(null);
            return data.createTypedArray((Parcelable.Creator<?>) creator);
        }
        throw new IllegalArgumentException("unsupported array component: " + component.getName());
    }

    private Parcelable readParcelable(Parcel data, Class<?> type) throws Exception {
        // AIDL 生成代码用 writeTypedObject(Parcelable, 0)：presence int + writeToParcel。
        if (data.readInt() == 0) {
            return null;
        }
        Object creator = type.getField("CREATOR").get(null);
        Method createFromParcel = creator.getClass().getMethod("createFromParcel", Parcel.class);
        return (Parcelable) createFromParcel.invoke(creator, data);
    }

    private Object asInterface(Class<?> type, IBinder binder) throws Exception {
        if (binder == null) {
            return null;
        }
        Method method = mAsInterface.get(type);
        if (method == null) {
            method = Class.forName(type.getName() + "$Stub").getMethod("asInterface", IBinder.class);
            mAsInterface.put(type, method);
        }
        return method.invoke(null, binder);
    }

    private void writeResult(Parcel reply, Method method, Object result) throws Exception {
        Class<?> returnType = method.getReturnType();
        if (returnType == void.class) {
            return;
        }
        if (returnType == boolean.class || returnType == Boolean.class) {
            boolean value = false;
            if (result instanceof Boolean) {
                value = (Boolean) result;
            } else if (result instanceof Number) {
                value = ((Number) result).intValue() != 0;
            }
            reply.writeInt(value ? 1 : 0);
            return;
        }
        if (returnType == int.class || returnType == Integer.class) {
            reply.writeInt(result instanceof Number ? ((Number) result).intValue() : 0);
            return;
        }
        if (returnType == long.class || returnType == Long.class) {
            reply.writeLong(result instanceof Number ? ((Number) result).longValue() : 0);
            return;
        }
        if (returnType == float.class || returnType == Float.class) {
            reply.writeFloat(result instanceof Number ? ((Number) result).floatValue() : 0);
            return;
        }
        if (returnType == double.class || returnType == Double.class) {
            reply.writeDouble(result instanceof Number ? ((Number) result).doubleValue() : 0);
            return;
        }
        if (returnType == String.class) {
            reply.writeString((String) result);
            return;
        }
        if (returnType == IBinder.class) {
            reply.writeStrongBinder((IBinder) result);
            return;
        }
        if (IInterface.class.isAssignableFrom(returnType)) {
            reply.writeStrongBinder(result == null ? null : ((IInterface) result).asBinder());
            return;
        }
        if (List.class.isAssignableFrom(returnType)) {
            writeList(reply, method, (List<?>) result);
            return;
        }
        if (Parcelable.class.isAssignableFrom(returnType)) {
            // 与 AIDL 生成的 writeTypedObject 编码一致：presence int + writeToParcel。
            if (result == null) {
                reply.writeInt(0);
            } else {
                reply.writeInt(1);
                ((Parcelable) result).writeToParcel(reply, 0);
            }
            return;
        }
        reply.writeValue(result);
    }

    @SuppressWarnings("unchecked")
    private void writeList(Parcel reply, Method method, List<?> list) {
        Type generic = method.getGenericReturnType();
        if (generic instanceof ParameterizedType) {
            Type[] arguments = ((ParameterizedType) generic).getActualTypeArguments();
            if (arguments.length == 1 && arguments[0] == String.class) {
                reply.writeStringList((List<String>) list);
                return;
            }
        }
        reply.writeTypedList((List<? extends Parcelable>) list);
    }
}
