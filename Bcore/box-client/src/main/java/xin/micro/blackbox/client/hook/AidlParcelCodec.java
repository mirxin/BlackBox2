/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
package xin.micro.blackbox.client.hook;

import android.os.Bundle;
import android.os.IBinder;
import android.os.IInterface;
import android.os.Parcel;
import android.os.Parcelable;
import android.text.TextUtils;
import android.util.Log;

import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.lang.reflect.ParameterizedType;
import java.lang.reflect.Type;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

import xin.micro.blackbox.utils.compat.ParceledListSliceCompat;

/** AIDL Parcel 编解码（native binder 拦截专用）：按方法声明类型读写，解码失败返回 null 交 native 转发。 */
@SuppressWarnings("deprecation")
public final class AidlParcelCodec {
    // 参数方向：IN；OUT 不在 data 里、只写 reply；INOUT 在 data 且写 reply。
    public static final int DIR_IN = 0;

    public static final int DIR_OUT = 1;

    public static final int DIR_INOUT = 2;
    private static final String TAG = "AidlParcelCodec";

    // 编码变体位：Parcelable 带 presence int / Bundle 按 writeTypedObject。
    private static final int VARIANT_PARCELABLE_PRESENCE = 1;

    private static final int VARIANT_BUNDLE_TYPED = 1 << 1;

    // @hide，按类名匹配；读 AttributionSourceState 绕开 enforceCallingUidAndPid。
    private static final String ATTRIBUTION_SOURCE = "android.content.AttributionSource";

    // reply 里每个 Parcelable 都带此 flag（部分 writeToParcel 据此 dispose/release）。
    private static final int RETURN_VALUE = Parcelable.PARCELABLE_WRITE_RETURN_VALUE;

    // 尝试顺序，命中后缓存在 MethodInfo.variant。
    private static final int[] VARIANTS = {
            VARIANT_PARCELABLE_PRESENCE | VARIANT_BUNDLE_TYPED,
            VARIANT_PARCELABLE_PRESENCE,
            VARIANT_BUNDLE_TYPED,
            0,
    };
    private static final Map<Method, MethodInfo> methods = new ConcurrentHashMap<>();
    private AidlParcelCodec() {
    }

    /** 从 data 当前指针读全部参数；方向表长度不符或所有变体失败返回 null（指针还原）。 */
    public static Object[] decodeArgs(Parcel data, Method method, int[] directions) {
        if (data == null || method == null) {
            return null;
        }
        MethodInfo info = infoOf(method);
        final int[] dirs;
        // 方向表长度必须与参数个数一致：绝不降级为全 IN。
        if (directions == null) {
            dirs = null;
        } else if (directions.length != info.rawTypes.length) {
            Log.w(TAG, "direction table length " + directions.length + " != "
                    + info.rawTypes.length + " for " + method.getName()
                    + ", fallback to forward");
            return null;
        } else {
            dirs = directions;
        }
        final int end = data.dataSize();
        final int start = data.dataPosition();

        int preferred = info.variant;
        if (preferred >= 0) {
            Object[] args = tryDecode(data, info, preferred, end, dirs);
            if (args != null) {
                return args;
            }

            // 缓存变体失效（换调用方 / 手写 Parcel），全量重试。
            info.variant = -1;
        }
        for (int variant : VARIANTS) {
            if (variant == preferred) {
                continue;
            }
            data.setDataPosition(start);
            Object[] args = tryDecode(data, info, variant, end, dirs);
            if (args != null) {
                info.variant = variant;
                return args;
            }
        }
        data.setDataPosition(start);
        Log.w(TAG, "cannot decode args of " + method.getName() + ", fallback to forward");
        return null;
    }

    private static Object[] tryDecode(Parcel data, MethodInfo info, int variant, int end,
                                      int[] directions) {
        final int start = data.dataPosition();
        try {
            Object[] args = new Object[info.rawTypes.length];
            for (int i = 0; i < args.length; i++) {
                final int direction = directions == null ? DIR_IN : directions[i];
                final int before = data.dataPosition();
                final Object value = readValue(data, info.genericTypes[i], info.rawTypes[i],
                        variant, info, direction);
                final int after = data.dataPosition();
                // out 非数组不读 data；其余参数至少消耗 4 字节（越界读返回 0 且不推进）。
                if (direction == DIR_OUT && !info.rawTypes[i].isArray()) {
                    if (after != before) {
                        throw new IllegalArgumentException("out param consumed data");
                    }
                } else if (after <= before) {
                    throw new IllegalArgumentException("param consumed no data");
                }
                args[i] = value;
            }
            // 必须正好读到 dataSize。
            if (data.dataPosition() == end) {
                return args;
            }

        } catch (Throwable t) {
            // Malformed payload: caller forwards the raw transaction.
        }
        data.setDataPosition(start);
        return null;
    }

    private static Object readValue(Parcel data, Type genericType, Class<?> rawType,
                                    int variant, MethodInfo info, int direction)
            throws Exception {
        if (direction == DIR_OUT) {
            if (rawType.isArray()) {
                return readOutArray(data, rawType.getComponentType());
            }
            return emptyOutValue(rawType);
        }
        if (rawType == int.class || rawType == Integer.class) {
            return data.readInt();
        }
        if (rawType == long.class || rawType == Long.class) {
            return data.readLong();
        }
        if (rawType == boolean.class || rawType == Boolean.class) {
            return data.readInt() != 0;
        }
        if (rawType == float.class || rawType == Float.class) {
            return data.readFloat();
        }
        if (rawType == double.class || rawType == Double.class) {
            return data.readDouble();
        }
        if (rawType == byte.class || rawType == Byte.class) {
            return (byte) data.readInt();
        }
        if (rawType == char.class || rawType == Character.class) {
            return (char) data.readInt();
        }
        if (rawType == short.class || rawType == Short.class) {
            return (short) data.readInt();
        }
        if (rawType == String.class) {
            return data.readString();
        }
        if (rawType == CharSequence.class) {
            // AIDL: presence int + TextUtils.writeToParcel（不是 writeString）。
            if (data.readInt() == 0) {
                return null;
            }
            return TextUtils.CHAR_SEQUENCE_CREATOR.createFromParcel(data);
        }
        if (rawType == IBinder.class) {
            return data.readStrongBinder();
        }
        if (rawType == Bundle.class) {
            // writeBundle 无 presence；writeTypedObject 带 presence。
            ClassLoader loader = AidlParcelCodec.class.getClassLoader();
            if ((variant & VARIANT_BUNDLE_TYPED) != 0) {
                return data.readInt() != 0 ? data.readBundle(loader) : null;
            }
            return data.readBundle(loader);
        }
        if (rawType == Object.class) {
            return data.readValue(AidlParcelCodec.class.getClassLoader());
        }
        if (List.class.isAssignableFrom(rawType)) {
            return readList(data, genericType, info);
        }
        if (Map.class.isAssignableFrom(rawType)) {
            return readMap(data, genericType, variant, info);
        }
        if (rawType.isArray()) {
            return readArray(data, rawType.getComponentType());
        }
        // Android 12+ @hide。
        if (ATTRIBUTION_SOURCE.equals(rawType.getName())) {
            return readAttributionSource(data, variant, info);
        }
        if (Parcelable.class.isAssignableFrom(rawType)) {
            Parcelable.Creator<?> creator = info.creatorOf(rawType);
            if ((variant & VARIANT_PARCELABLE_PRESENCE) != 0) {
                return data.readInt() != 0 ? creator.createFromParcel(data) : null;
            }
            return creator.createFromParcel(data);
        }
        if (rawType.isInterface()) {
            // AIDL 接口参数以 binder 传递，经 $Stub.asInterface 还原。
            IBinder binder = data.readStrongBinder();
            return binder == null ? null : info.asInterfaceOf(rawType, binder);
        }
        throw new IllegalArgumentException("unsupported parameter type: " + rawType.getName());
    }

    private static Object readOutArray(Parcel data, Class<?> component) {
        // 线上格式：长度 int（负数=null，上限 1M 同 AIDL 生成代码）。
        final int length = data.readInt();
        if (length > 1000000) {
            throw new IllegalArgumentException("out array too large: " + length);
        }
        if (length < 0) {
            return null;
        }
        if (component == int.class || component == Integer.class) {
            return new int[length];
        }
        if (component == long.class || component == Long.class) {
            return new long[length];
        }
        if (component == byte.class || component == Byte.class) {
            return new byte[length];
        }
        if (component == boolean.class || component == Boolean.class) {
            return new boolean[length];
        }
        if (component == char.class || component == Character.class) {
            return new char[length];
        }
        if (component == float.class || component == Float.class) {
            return new float[length];
        }
        if (component == double.class || component == Double.class) {
            return new double[length];
        }
        if (component == String.class || component == CharSequence.class) {
            return new String[length];
        }
        if (!component.isPrimitive()) {
            return java.lang.reflect.Array.newInstance(component, length);
        }
        throw new IllegalArgumentException("unsupported out array: " + component.getName());
    }

    // out 非数组：给可写空对象（Parcelable 需无参构造器）。
    private static Object emptyOutValue(Class<?> rawType) {
        if (rawType == Bundle.class) {
            return new Bundle();
        }
        if (rawType == IBinder.class || rawType.isInterface()) {
            return null;
        }
        if (List.class.isAssignableFrom(rawType)) {
            return new ArrayList<>();
        }
        if (Map.class.isAssignableFrom(rawType)) {
            return new HashMap<>();
        }
        if (Parcelable.class.isAssignableFrom(rawType)) {
            try {
                return rawType.getDeclaredConstructor().newInstance();
            } catch (Throwable t) {
                throw new IllegalArgumentException(
                        "cannot instantiate out parameter " + rawType.getName(), t);
            }
        }
        throw new IllegalArgumentException("unsupported out parameter: " + rawType.getName());
    }

    private static Object readList(Parcel data, Type genericType, MethodInfo info) throws Exception {
        // String / Parcelable 元素走专用列表编码。
        Type element = elementTypeOf(genericType);
        if (element == String.class) {
            return data.createStringArrayList();
        }
        if (element instanceof Class && Parcelable.class.isAssignableFrom((Class<?>) element)) {
            return data.createTypedArrayList(info.creatorOf((Class<?>) element));
        }
        return data.readArrayList(AidlParcelCodec.class.getClassLoader());
    }

    /** AIDL Map<K,V>：size int（<0=null）+ 每项 writeString(key) + value 按声明类型；裸 Map 才 readHashMap。 */
    private static Object readMap(Parcel data, Type genericType, int variant, MethodInfo info)
            throws Exception {
        final Type valueType = mapValueTypeOf(genericType);
        if (valueType == null) {
            return data.readHashMap(AidlParcelCodec.class.getClassLoader());
        }
        final int size = data.readInt();
        if (size < 0) {
            return null;
        }
        if (size > 1000000) {
            throw new IllegalArgumentException("map too large: " + size);
        }
        final Class<?> valueRaw = rawOf(valueType);
        if (valueRaw == null) {
            throw new IllegalArgumentException("unsupported map value type " + valueType);
        }
        final Map<Object, Object> map = new HashMap<>();
        for (int i = 0; i < size; i++) {
            final String key = data.readString();
            final Object value = readValue(data, valueType, valueRaw, variant, info, DIR_IN);
            map.put(key, value);
        }
        return map;
    }

    private static Object readArray(Parcel data, Class<?> component) {
        if (component == String.class) {
            return data.createStringArray();
        }
        if (component == int.class || component == Integer.class) {
            return data.createIntArray();
        }
        if (component == long.class || component == Long.class) {
            return data.createLongArray();
        }
        if (component == byte.class || component == Byte.class) {
            return data.createByteArray();
        }
        if (component == boolean.class || component == Boolean.class) {
            return data.createBooleanArray();
        }
        if (component == char.class || component == Character.class) {
            return data.createCharArray();
        }
        if (component == float.class || component == Float.class) {
            return data.createFloatArray();
        }
        if (component == double.class || component == Double.class) {
            return data.createDoubleArray();
        }
        if (Parcelable.class.isAssignableFrom(component)) {
            Parcelable.Creator<?> creator = creatorOf(component);
            if (creator != null) {
                return data.createTypedArray(creator);
            }
        }

        // 其余类型兜底 readArray（长度 + 逐项 readValue）。
        return data.readArray(AidlParcelCodec.class.getClassLoader());
    }

    /** 写 reply：先返回值，再按参数顺序写 out/inout；调用方已 writeNoException。 */
    public static void writeResult(Parcel reply, Method method, Object result,
                                   int[] directions, Object[] args) throws Exception {
        if (reply == null || method == null) {
            return;
        }
        Class<?> type = method.getReturnType();
        if (type != void.class) {
            writeReturnValue(reply, method, type, result);
        }
        if (directions == null || args == null) {
            return;
        }
        final int count = Math.min(directions.length, args.length);
        for (int i = 0; i < count; i++) {
            if (directions[i] == DIR_IN) {
                continue;
            }
            writeOutArg(reply, method.getParameterTypes()[i],
                    method.getGenericParameterTypes()[i], args[i]);
        }
    }

    private static void writeReturnValue(Parcel reply, Method method, Class<?> type, Object result)
            throws Exception {
        if (type == boolean.class || type == Boolean.class) {
            reply.writeInt(asBoolean(result) ? 1 : 0);
            return;
        }
        if (type == int.class || type == Integer.class) {
            reply.writeInt(asInt(result));
            return;
        }
        if (type == long.class || type == Long.class) {
            reply.writeLong(asLong(result));
            return;
        }
        if (type == float.class || type == Float.class) {
            reply.writeFloat(result instanceof Number ? ((Number) result).floatValue() : 0f);
            return;
        }
        if (type == double.class || type == Double.class) {
            reply.writeDouble(result instanceof Number ? ((Number) result).doubleValue() : 0d);
            return;
        }
        if (type == byte.class || type == Byte.class) {
            reply.writeInt(result instanceof Number ? ((Number) result).byteValue() : 0);
            return;
        }
        if (type == short.class || type == Short.class) {
            reply.writeInt(result instanceof Number ? ((Number) result).shortValue() : 0);
            return;
        }
        if (type == char.class || type == Character.class) {
            reply.writeInt(result instanceof Character ? (Character) result
                    : (result instanceof Number ? ((Number) result).intValue() : 0));
            return;
        }
        if (type == String.class) {
            reply.writeString(result == null ? null : String.valueOf(result));
            return;
        }
        if (type == CharSequence.class) {
            // 与 readValue 对称：presence + TextUtils。
            if (result == null) {
                reply.writeInt(0);
            } else {
                reply.writeInt(1);
                TextUtils.writeToParcel((CharSequence) result, reply, RETURN_VALUE);
            }
            return;
        }
        if (type == IBinder.class) {
            reply.writeStrongBinder(result instanceof IBinder ? (IBinder) result : null);
            return;
        }
        if (IInterface.class.isAssignableFrom(type)) {
            reply.writeStrongBinder(result instanceof IInterface
                    ? ((IInterface) result).asBinder() : null);
            return;
        }
        if (List.class.isAssignableFrom(type)) {
            writeList(reply, method, result);
            return;
        }
        if (Map.class.isAssignableFrom(type)) {
            writeMap(reply, method.getGenericReturnType(), result, RETURN_VALUE);
            return;
        }
        if (type.isArray()) {
            writeArray(reply, type.getComponentType(), result);
            return;
        }
        if (Parcelable.class.isAssignableFrom(type)) {
            writeParcelable(reply, type, result);
            return;
        }

        // 未知类型保持旧行为：对称 writeValue。
        reply.writeValue(result);
    }

    /** 写 out/inout 参数：Parcelable/Bundle/CharSequence 带 presence；out 在 AIDL 中只有引用类型。 */
    private static void writeOutArg(Parcel reply, Class<?> type, Type genericType, Object value) {
        if (type.isArray()) {
            writeArray(reply, type.getComponentType(), value);
            return;
        }

        final int flags = RETURN_VALUE;
        if (type == Bundle.class) {
            if (value instanceof Bundle) {
                reply.writeInt(1);
                ((Bundle) value).writeToParcel(reply, flags);
            } else {
                reply.writeInt(0);
            }
            return;
        }
        if (type == CharSequence.class) {
            if (value == null) {
                reply.writeInt(0);
            } else {
                reply.writeInt(1);
                TextUtils.writeToParcel((CharSequence) value, reply, flags);
            }
            return;
        }
        if (Parcelable.class.isAssignableFrom(type)) {
            if (value == null) {
                reply.writeInt(0);
                return;
            }
            final Parcelable parcelable = coerceParcelable(type, value);
            if (parcelable == null) {
                // 类型不符不能硬写：客户端按声明的 CREATOR 解析会读坏。
                throw new IllegalArgumentException("out arg type mismatch: declared "
                        + type.getName() + ", actual " + value.getClass().getName());
            }
            reply.writeInt(1);
            parcelable.writeToParcel(reply, flags);
            return;
        }
        if (type == IBinder.class) {
            reply.writeStrongBinder(value instanceof IBinder ? (IBinder) value : null);
            return;
        }
        if (List.class.isAssignableFrom(type)) {
            writeListUntyped(reply, genericType, value, flags);
            return;
        }
        if (Map.class.isAssignableFrom(type)) {
            writeMap(reply, genericType, value, flags);
            return;
        }

        Log.w(TAG, "cannot write out arg of type " + type.getName());
        reply.writeValue(null);
    }

    @SuppressWarnings("unchecked")
    private static void writeList(Parcel reply, Method method, Object result) {
        List<?> list = toList(result);
        Type element = elementTypeOf(method.getGenericReturnType());
        if (element == String.class) {
            reply.writeStringList((List<String>) list);
            return;
        }
        if (element instanceof Class && Parcelable.class.isAssignableFrom((Class<?>) element)) {
            // writeTypedList(flags) 是包私有；自写 length + 逐项 presence + writeToParcel(flags)。
            writeTypedList(reply, (List<? extends Parcelable>) list, RETURN_VALUE);
            return;
        }

        reply.writeList(list);
    }

    private static List<?> toList(Object result) {
        if (result instanceof List) {
            return (List<?>) result;
        }
        if (ParceledListSliceCompat.isParceledListSlice(result)) {
            List<?> unwrapped = ParceledListSliceCompat.getList(result);
            if (unwrapped != null) {
                return unwrapped;
            }
        }
        return new ArrayList<>();
    }

    /** 对称 readMap：size（null=-1）+ writeString(key) + value 按声明类型；运行时类型须兼容声明。 */
    private static void writeMap(Parcel reply, Type genericType, Object value, int flags) {
        final Type valueType = mapValueTypeOf(genericType);
        if (valueType == null) {
            reply.writeMap((Map) value);
            return;
        }
        if (value == null) {
            reply.writeInt(-1);
            return;
        }
        if (!(value instanceof Map)) {
            throw new IllegalArgumentException("map type mismatch: actual "
                    + value.getClass().getName());
        }
        final Class<?> valueRaw = rawOf(valueType);
        if (valueRaw == null) {
            throw new IllegalArgumentException("unsupported map value type " + valueType);
        }
        final Map<?, ?> map = (Map<?, ?>) value;
        reply.writeInt(map.size());
        for (Map.Entry<?, ?> entry : map.entrySet()) {
            final Object key = entry.getKey();
            if (key != null && !(key instanceof String)) {
                throw new IllegalArgumentException("map key must be String: actual "
                        + key.getClass().getName());
            }
            reply.writeString((String) key);
            final Object item = entry.getValue();
            if (item != null && !valueRaw.isInstance(item)) {
                throw new IllegalArgumentException("map value type mismatch: declared "
                        + valueRaw.getName() + ", actual " + item.getClass().getName());
            }
            writeValue(reply, valueType, valueRaw, item, flags);
        }
    }

    private static void writeListUntyped(Parcel reply, Type genericType, Object value, int flags) {
        // 按声明泛型元素类型写 List。
        final Type element = elementTypeOf(genericType);
        if (element == String.class) {
            @SuppressWarnings("unchecked")
            List<String> strings = (List<String>) value;
            reply.writeStringList(strings);
            return;
        }
        if (element instanceof Class && Parcelable.class.isAssignableFrom((Class<?>) element)) {
            @SuppressWarnings("unchecked")
            List<? extends Parcelable> items = (List<? extends Parcelable>) value;
            writeTypedList(reply, items, flags);
            return;
        }
        reply.writeList((List<?>) value);
    }

    // 按声明类型编码 Map value / 嵌套值；类型不符抛异常避免写坏 reply。
    private static void writeValue(Parcel reply, Type genericType, Class<?> type, Object value,
                                   int flags) {
        if (type == null) {
            reply.writeValue(value);
            return;
        }
        if (type == String.class) {
            if (value != null && !(value instanceof String)) {
                throw new IllegalArgumentException("map value type mismatch: declared "
                        + String.class.getName() + ", actual " + value.getClass().getName());
            }
            reply.writeString((String) value);
            return;
        }
        if (type == CharSequence.class) {
            if (value == null) {
                reply.writeInt(0);
            } else {
                reply.writeInt(1);
                TextUtils.writeToParcel((CharSequence) value, reply, flags);
            }
            return;
        }
        if (type == boolean.class || type == Boolean.class) {
            reply.writeInt(asBoolean(value) ? 1 : 0);
            return;
        }
        if (type == int.class || type == Integer.class) {
            reply.writeInt(asInt(value));
            return;
        }
        if (type == long.class || type == Long.class) {
            reply.writeLong(asLong(value));
            return;
        }
        if (type == float.class || type == Float.class) {
            reply.writeFloat(value instanceof Number ? ((Number) value).floatValue() : 0f);
            return;
        }
        if (type == double.class || type == Double.class) {
            reply.writeDouble(value instanceof Number ? ((Number) value).doubleValue() : 0d);
            return;
        }
        if (type == byte.class || type == Byte.class) {
            reply.writeInt(value instanceof Number ? ((Number) value).byteValue() : 0);
            return;
        }
        if (type == short.class || type == Short.class) {
            reply.writeInt(value instanceof Number ? ((Number) value).shortValue() : 0);
            return;
        }
        if (type == char.class || type == Character.class) {
            reply.writeInt(value instanceof Character ? (Character) value
                    : (value instanceof Number ? ((Number) value).intValue() : 0));
            return;
        }
        if (type == IBinder.class) {
            reply.writeStrongBinder(value instanceof IBinder ? (IBinder) value : null);
            return;
        }
        if (IInterface.class.isAssignableFrom(type)) {
            reply.writeStrongBinder(value instanceof IInterface
                    ? ((IInterface) value).asBinder() : null);
            return;
        }
        if (List.class.isAssignableFrom(type)) {
            writeListUntyped(reply, genericType, value, flags);
            return;
        }
        if (Map.class.isAssignableFrom(type)) {
            writeMap(reply, genericType, value, flags);
            return;
        }
        if (Parcelable.class.isAssignableFrom(type)) {
            if (value == null) {
                reply.writeInt(0);
                return;
            }
            final Parcelable parcelable = coerceParcelable(type, value);
            if (parcelable == null) {
                throw new IllegalArgumentException("map value type mismatch: declared "
                        + type.getName() + ", actual " + value.getClass().getName());
            }
            reply.writeInt(1);
            parcelable.writeToParcel(reply, flags);
            return;
        }
        throw new IllegalArgumentException("unsupported map value type: " + type.getName());
    }

    private static void writeArray(Parcel reply, Class<?> component, Object result) {
        if (component == String.class) {
            reply.writeStringArray((String[]) result);
        } else if (component == int.class || component == Integer.class) {
            reply.writeIntArray((int[]) result);
        } else if (component == long.class || component == Long.class) {
            reply.writeLongArray((long[]) result);
        } else if (component == byte.class || component == Byte.class) {
            reply.writeByteArray((byte[]) result);
        } else if (component == boolean.class || component == Boolean.class) {
            reply.writeBooleanArray((boolean[]) result);
        } else if (component == char.class || component == Character.class) {
            reply.writeCharArray((char[]) result);
        } else if (component == float.class || component == Float.class) {
            reply.writeFloatArray((float[]) result);
        } else if (component == double.class || component == Double.class) {
            reply.writeDoubleArray((double[]) result);
        } else if (Parcelable.class.isAssignableFrom(component)) {
            // 数组自带长度；Parcelable 数组带 RETURN_VALUE，元素须匹配声明类型。
            if (result != null) {
                if (!(result instanceof Parcelable[])) {
                    throw new IllegalArgumentException("array type mismatch: declared "
                            + component.getName() + "[], actual " + result.getClass().getName());
                }
                for (Object item : (Parcelable[]) result) {
                    if (item != null && !component.isInstance(item)) {
                        throw new IllegalArgumentException("array element type mismatch: "
                                + "declared " + component.getName() + ", actual "
                                + item.getClass().getName());
                    }
                }
            }
            reply.writeTypedArray((Parcelable[]) result, RETURN_VALUE);
        } else {
            reply.writeArray((Object[]) result);
        }
    }

    // 线上格式：长度 int（null=-1）+ 逐项 presence int + writeToParcel(flags)。
    private static void writeTypedList(Parcel reply, List<? extends Parcelable> list, int flags) {
        if (list == null) {
            reply.writeInt(-1);
            return;
        }
        final int size = list.size();
        reply.writeInt(size);
        for (int i = 0; i < size; i++) {
            final Parcelable item = list.get(i);
            if (item == null) {
                reply.writeInt(0);
            } else {
                reply.writeInt(1);
                item.writeToParcel(reply, flags);
            }
        }
    }

    private static void writeParcelable(Parcel reply, Class<?> declaredType, Object result)
            throws Exception {
        if (result == null) {
            reply.writeInt(0);
            return;
        }
        final Parcelable parcelable = coerceParcelable(declaredType, result);
        if (parcelable == null) {
            // 运行时类型须匹配声明，否则客户端按声明 CREATOR 解析读坏。
            throw new IllegalArgumentException("return value type mismatch: declared "
                    + declaredType.getName() + ", actual " + result.getClass().getName());
        }
        reply.writeInt(1);
        parcelable.writeToParcel(reply, RETURN_VALUE);
    }

    /** 只接受声明类型实例，或 ParceledListSlice <- List；其余返回 null 由调用方抛。 */
    private static Parcelable coerceParcelable(Class<?> declaredType, Object value) {
        if (value instanceof Parcelable && declaredType.isInstance(value)) {
            return (Parcelable) value;
        }
        if (value instanceof List && ParceledListSliceCompat.isParceledListSliceType(
                declaredType)) {
            final Object slice = ParceledListSliceCompat.create((List<?>) value);
            if (slice instanceof Parcelable && declaredType.isInstance(slice)) {
                return (Parcelable) slice;
            }
        }
        return null;
    }

    private static boolean asBoolean(Object result) {
        if (result instanceof Boolean) {
            return (Boolean) result;
        }
        if (result instanceof Number) {
            return ((Number) result).intValue() != 0;
        }
        return false;
    }

    private static int asInt(Object result) {
        if (result instanceof Number) {
            return ((Number) result).intValue();
        }
        if (result instanceof Boolean) {
            return ((Boolean) result) ? 1 : 0;
        }
        return 0;
    }

    private static long asLong(Object result) {
        if (result instanceof Number) {
            return ((Number) result).longValue();
        }
        return 0L;
    }

    private static Type elementTypeOf(Type genericType) {
        if (genericType instanceof ParameterizedType) {
            Type[] arguments = ((ParameterizedType) genericType).getActualTypeArguments();
            if (arguments.length == 1) {
                return arguments[0];
            }
        }
        return null;
    }

    private static Type mapValueTypeOf(Type genericType) {
        if (genericType instanceof ParameterizedType) {
            Type[] arguments = ((ParameterizedType) genericType).getActualTypeArguments();
            if (arguments.length == 2) {
                return arguments[1];
            }
        }
        return null;
    }

    private static Class<?> rawOf(Type type) {
        if (type instanceof Class) {
            return (Class<?>) type;
        }
        if (type instanceof ParameterizedType) {
            Type raw = ((ParameterizedType) type).getRawType();
            return raw instanceof Class ? (Class<?>) raw : null;
        }
        if (type instanceof java.lang.reflect.WildcardType) {
            Type[] upper = ((java.lang.reflect.WildcardType) type).getUpperBounds();
            return upper.length > 0 ? rawOf(upper[0]) : null;
        }
        if (type instanceof java.lang.reflect.TypeVariable) {
            Type[] bounds = ((java.lang.reflect.TypeVariable<?>) type).getBounds();
            return bounds.length > 0 ? rawOf(bounds[0]) : null;
        }
        return null;
    }

    private static Parcelable.Creator<?> creatorOf(Class<?> type) {
        try {
            Field field = type.getField("CREATOR");
            Object value = field.get(null);
            if (value instanceof Parcelable.Creator) {
                return (Parcelable.Creator<?>) value;
            }
        } catch (Throwable ignored) {
            // 无 CREATOR 的类型交给调用方降级。
        }
        return null;
    }

    // 读 AttributionSourceState 再包成 AttributionSource，绕开 enforceCallingUidAndPid。
    private static Object readAttributionSource(Parcel data, int variant, MethodInfo info)
            throws Exception {
        if ((variant & VARIANT_PARCELABLE_PRESENCE) != 0 && data.readInt() == 0) {
            return null;
        }
        return info.attributionSourceOf().createFromParcel(data);
    }

    private static MethodInfo infoOf(Method method) {
        MethodInfo info = methods.get(method);
        if (info == null) {
            MethodInfo created = new MethodInfo(method);
            info = methods.putIfAbsent(method, created);
            if (info == null) {
                info = created;
            }
        }
        return info;
    }

    // 方法级缓存：类型数组、CREATOR、$Stub.asInterface、命中的编码变体。
    private static final class MethodInfo {
        final Method method;
        final Class<?>[] rawTypes;
        final Type[] genericTypes;
        private final Map<Class<?>, Parcelable.Creator<?>> creators = new HashMap<>();
        private final Map<Class<?>, Method> asInterfaces = new HashMap<>();

        // -1 = 未锁定。
        volatile int variant = -1;

        // 跳过 uid 校验的 AttributionSource Creator 缓存。
        private volatile Parcelable.Creator<?> attributionSource;

        MethodInfo(Method method) {
            this.method = method;
            this.rawTypes = method.getParameterTypes();
            this.genericTypes = method.getGenericParameterTypes();
        }

        Parcelable.Creator<?> creatorOf(Class<?> type) {
            synchronized (creators) {
                Parcelable.Creator<?> creator = creators.get(type);
                if (creator == null) {
                    creator = AidlParcelCodec.creatorOf(type);
                    if (creator == null) {
                        throw new IllegalStateException("no CREATOR on " + type.getName());
                    }
                    creators.put(type, creator);
                }
                return creator;
            }
        }

        Object asInterfaceOf(Class<?> type, IBinder binder) throws Exception {
            Method asInterface;
            synchronized (asInterfaces) {
                asInterface = asInterfaces.get(type);
                if (asInterface == null) {
                    Class<?> stub = Class.forName(type.getName() + "$Stub");
                    try {
                        asInterface = stub.getMethod("asInterface", IBinder.class);
                    } catch (NoSuchMethodException e) {
                        asInterface = stub.getDeclaredMethod("asInterface", IBinder.class);
                        asInterface.setAccessible(true);
                    }
                    asInterfaces.put(type, asInterface);
                }
            }
            return asInterface.invoke(null, binder);
        }

        // AttributionSourceState.CREATOR 读出 state，再经 AttributionSource(state) 构造。
        Parcelable.Creator<?> attributionSourceOf() throws Exception {
            synchronized (creators) {
                Parcelable.Creator<?> cached = attributionSource;
                if (cached != null) {
                    return cached;
                }
                final Class<?> sourceClass = Class.forName(ATTRIBUTION_SOURCE);
                final Class<?> stateClass = Class.forName(ATTRIBUTION_SOURCE + "State");
                final java.lang.reflect.Constructor<?> ctor =
                        sourceClass.getConstructor(stateClass);
                final Object stateCreator = stateClass.getField("CREATOR").get(null);
                final Method createFromParcel = Parcelable.Creator.class
                        .getMethod("createFromParcel", Parcel.class);
                ctor.setAccessible(true);
                cached = new Parcelable.Creator<Object>() {
                    @Override
                    public Object createFromParcel(Parcel source) {
                        try {
                            Object state = createFromParcel.invoke(stateCreator, source);
                            return ctor.newInstance(state);
                        } catch (Throwable t) {
                            throw new IllegalStateException("cannot read " + ATTRIBUTION_SOURCE, t);
                        }
                    }

                    @Override
                    public Object[] newArray(int size) {
                        return new Object[size];
                    }
                };
                attributionSource = cached;
                return cached;
            }
        }
    }
}
