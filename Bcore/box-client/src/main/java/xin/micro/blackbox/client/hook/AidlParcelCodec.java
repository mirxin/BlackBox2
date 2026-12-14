package xin.micro.blackbox.client.hook;

import android.os.Bundle;
import android.os.IBinder;
import android.os.IInterface;
import android.os.Parcel;
import android.os.Parcelable;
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

/**
 * AIDL {@link Parcel} 编解码器（供 {@link InvocationBridgeBinder} / {@link NativeBinderRegistry}
 * 共用）。
 *
 * <p>两套 binder 级 hook 之前各写了一份「按参数类型读 Parcel / 按运行时类型写结果」的代码，
 * 其中 {@code BinderInvocationStubX} 那份（已删除，PackageManager 那套迁到 native 拦截后
 * 无人使用）有明显缺陷：</p>
 *
 * <ul>
 *   <li>Parcelable 参数（{@code ComponentName} / {@code Intent} / {@code VersionedPackage}）
 *       被直接交给 {@code CREATOR.createFromParcel()} 读，<b>没有跳过 AIDL 的 presence int</b>。
 *       读到的位置整体前移 4 字节，末尾校验必然失败 → {@code getActivityInfo} /
 *       {@code getServiceInfo} / {@code getReceiverInfo} / {@code getProviderInfo} 这几个
 *       「虚拟包内的组件查询」hook 长期静默失效（虚拟应用查不到自己的组件）。</li>
 *   <li>参数类型没覆盖 {@code IBinder} / {@code IInterface} / 泛型 {@code List} / 数组，
 *       遇到就返回 null 整条 hook 放弃。</li>
 *   <li>结果按 <b>运行时类型</b> 回写，而 binder 侧只认 <b>方法声明类型</b>：声明
 *       {@code void} 的方法被写入一个多余的 int；声明 {@code List<String>} 的方法被写成
 *       「presence + ParceledListSlice」，客户端按 {@code writeStringList} 的格式去读就错位。</li>
 * </ul>
 *
 * <p>本类把这两件事收拢成一份实现，并且：</p>
 *
 * <ol>
 *   <li><b>按方法声明编解码</b>：结果按 {@code method.getReturnType()} / 泛型返回类型写，
 *       参数按 {@code method.getParameterTypes()} 读。</li>
 *   <li><b>编码变体自协商</b>：AIDL 对 {@code Bundle}（{@code writeBundle} 长度前缀 vs
 *       {@code writeTypedObject} presence+Bundle）、对 Parcelable 是否带 presence 位，在不同
 *       生成器/手写 Parcel 之间并不统一。这里按「解析完必须正好读到 dataSize」校验几种组合，
 *       命中后把变体号缓存在方法上，后续调用只走命中的那一种（热路径无额外开销）。</li>
 *   <li><b>热路径零反射</b>：{@code CREATOR}、接口的 {@code $Stub.asInterface}、泛型 List 的
 *       元素类型全部在方法级 {@link MethodInfo} 里缓存，一次 binder 事务里只剩 Parcel 读写。</li>
 * </ol>
 *
 * <p>编解码失败一律返回 {@code null} 交给调用方「退化成纯转发」：少一个 hook 可以接受，
 * 把参数读错或把结果写错格式绝不可以。</p>
 */
@SuppressWarnings("deprecation") // Parcel#readArrayList/readArray 是 AIDL 线上格式，无替代品
public final class AidlParcelCodec {

    private static final String TAG = "AidlParcelCodec";

    /** Parcelable 是否带 presence int（AIDL {@code writeTypedObject} 语义）。 */
    private static final int VARIANT_PARCELABLE_PRESENCE = 1;
    /** {@code Bundle} 是否按 {@code writeTypedObject} 编码（带 presence），否则按 {@code writeBundle}。 */
    private static final int VARIANT_BUNDLE_TYPED = 1 << 1;

    /**
     * 变体尝试顺序：先试「最标准」的 modern AIDL 编码（Parcelable 带 presence、Bundle 按
     * writeTypedObject 编码）。
     * 命中后会写回 {@link MethodInfo#variant}，后续调用直接命中。
     */
    private static final int[] VARIANTS = {
            VARIANT_PARCELABLE_PRESENCE | VARIANT_BUNDLE_TYPED,
            VARIANT_PARCELABLE_PRESENCE,
            VARIANT_BUNDLE_TYPED,
            0,
    };

    private static final Map<Method, MethodInfo> methods = new ConcurrentHashMap<>();

    private AidlParcelCodec() {
    }

    // ---------------------------------------------------------------- 解码

    /**
     * 从 {@code data} 当前指针位置读出 {@code method} 的全部参数。
     *
     * <p>调用方必须已经把指针移到「接口描述符之后、第一个参数之前」（即
     * {@code enforceInterface()} 之后）。成功时指针停在 {@code dataSize()}。
     * 失败（任何变体都对不上）时指针被还原到进入时的位置并返回 {@code null}。</p>
     */
    public static Object[] decodeArgs(Parcel data, Method method) {
        if (data == null || method == null) {
            return null;
        }
        MethodInfo info = infoOf(method);
        final int end = data.dataSize();
        final int start = data.dataPosition();

        int preferred = info.variant;
        if (preferred >= 0) {
            Object[] args = tryDecode(data, info, preferred, end);
            if (args != null) {
                return args;
            }
            // 缓存过的变体失效（换了个调用方 / 手写 Parcel），退回全量尝试。
            info.variant = -1;
        }
        for (int variant : VARIANTS) {
            if (variant == preferred) {
                continue;
            }
            data.setDataPosition(start);
            Object[] args = tryDecode(data, info, variant, end);
            if (args != null) {
                info.variant = variant;
                return args;
            }
        }
        data.setDataPosition(start);
        Log.w(TAG, "cannot decode args of " + method.getName() + ", fallback to forward");
        return null;
    }

    /**
     * 调用方（{@code transact()}）侧的入口：先把 Parcel 指针跳过<b>接口令牌</b>，再解码参数。
     *
     * <p>{@code Parcel::writeInterfaceToken()} 在非 RPC 事务里先写三个 int32
     * （strictModePolicy、callingWorkSourceUid、{@code kHeader = B_PACK_CHARS('S','Y','S','T')}），
     * 然后才是 {@code writeString16(描述符)}；而 RPC / 手写 Parcel 场景只有纯 String16。
     * 两种都试，且用「解码完正好读到 dataSize」做校验。</p>
     */
    public static Object[] decodeArgsAfterInterfaceToken(Parcel data, Method method) {
        if (data == null || method == null) {
            return null;
        }
        final int start = data.dataPosition();
        int[] headerInts = {3, 0};
        for (int headerCount : headerInts) {
            data.setDataPosition(start);
            try {
                for (int i = 0; i < headerCount; i++) {
                    data.readInt();
                }
                // 描述符（读出来即跳过）：长度 int32 + UTF-16 字符 + 补齐。
                data.readString();
            } catch (Throwable ignored) {
                continue;
            }
            Object[] args = decodeArgs(data, method);
            if (args != null) {
                return args;
            }
        }
        data.setDataPosition(start);
        return null;
    }

    private static Object[] tryDecode(Parcel data, MethodInfo info, int variant, int end) {
        final int start = data.dataPosition();
        try {
            Object[] args = new Object[info.rawTypes.length];
            for (int i = 0; i < args.length; i++) {
                args[i] = readValue(data, info.genericTypes[i], info.rawTypes[i], variant, info);
            }
            if (data.dataPosition() == end) {
                return args;
            }
            // 没读到末尾：可能是尾部还有 AIDL 未声明的东西，也可能读错位置。
            // 严格判定，宁可退化成转发。
        } catch (Throwable t) {
            // 换一个变体再试
        }
        data.setDataPosition(start);
        return null;
    }

    private static Object readValue(Parcel data, Type genericType, Class<?> rawType,
                                    int variant, MethodInfo info) throws Exception {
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
            return data.readString();
        }
        if (rawType == IBinder.class) {
            return data.readStrongBinder();
        }
        if (rawType == Bundle.class) {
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
            // AIDL 的 Map 是 Java-only 类型（例如 notifyDexLoad 的
            // classLoaderContextMap），线上格式是 Parcel#writeMap：先写元素个数，再逐项
            // writeValue，**没有** Parcelable 那种 presence 位。这里不能套用
            // VARIANT_PARCELABLE_PRESENCE，否则会把元素个数当成 presence 读掉。
            return data.readHashMap(AidlParcelCodec.class.getClassLoader());
        }
        if (rawType.isArray()) {
            return readArray(data, rawType.getComponentType());
        }
        if (Parcelable.class.isAssignableFrom(rawType)) {
            Parcelable.Creator<?> creator = info.creatorOf(rawType);
            if ((variant & VARIANT_PARCELABLE_PRESENCE) != 0) {
                return data.readInt() != 0 ? creator.createFromParcel(data) : null;
            }
            return creator.createFromParcel(data);
        }
        if (rawType.isInterface()) {
            // AIDL 接口参数一律以 binder 传入，进程内用 $Stub.asInterface 还原成 dex 定义的代理。
            IBinder binder = data.readStrongBinder();
            return binder == null ? null : info.asInterfaceOf(rawType, binder);
        }
        throw new IllegalArgumentException("unsupported parameter type: " + rawType.getName());
    }

    private static Object readList(Parcel data, Type genericType, MethodInfo info) throws Exception {
        Type element = elementTypeOf(genericType);
        if (element == String.class || element == CharSequence.class) {
            return data.createStringArrayList();
        }
        if (element instanceof Class && Parcelable.class.isAssignableFrom((Class<?>) element)) {
            return data.createTypedArrayList(info.creatorOf((Class<?>) element));
        }
        return data.readArrayList(AidlParcelCodec.class.getClassLoader());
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
        // 兜底：AIDL 的 readArray 对其它类型也走 Object[]（数组长度 + 逐项 readValue）。
        return data.readArray(AidlParcelCodec.class.getClassLoader());
    }

    // ---------------------------------------------------------------- 编码结果

    /**
     * 按 {@code method} 的<b>声明返回类型</b>把 {@code result} 写进 {@code reply}。
     *
     * <p>调用方负责先写 {@code writeNoException()}；{@code void} 方法这里不写任何东西。</p>
     */
    public static void writeResult(Parcel reply, Method method, Object result) throws Exception {
        if (reply == null || method == null) {
            return;
        }
        Class<?> type = method.getReturnType();
        if (type == void.class) {
            return;
        }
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
        if (type == String.class || type == CharSequence.class) {
            reply.writeString(result == null ? null : String.valueOf(result));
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
        if (type.isArray()) {
            writeArray(reply, type.getComponentType(), result);
            return;
        }
        if (Parcelable.class.isAssignableFrom(type)) {
            writeParcelable(reply, result);
            return;
        }
        // 未知类型：保持旧行为，写 readValue 的对称编码。
        reply.writeValue(result);
    }

    @SuppressWarnings("unchecked")
    private static void writeList(Parcel reply, Method method, Object result) {
        List<?> list = toList(result);
        Type element = elementTypeOf(method.getGenericReturnType());
        if (element == String.class || element == CharSequence.class) {
            reply.writeStringList((List<String>) list);
            return;
        }
        if (element instanceof Class && Parcelable.class.isAssignableFrom((Class<?>) element)) {
            reply.writeTypedList((List<? extends Parcelable>) list);
            return;
        }
        // 声明是裸 List（或解析不出元素类型）：AIDL 用 writeList，逐项 writeValue。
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
            reply.writeTypedArray((Parcelable[]) result, 0);
        } else {
            reply.writeArray((Object[]) result);
        }
    }

    private static void writeParcelable(Parcel reply, Object result) throws Exception {
        if (result == null) {
            reply.writeInt(0);
            return;
        }
        if (!(result instanceof Parcelable)) {
            // 声明 Parcelable 但 hook 给了 List（例如 ParceledListSlice）：补一层切片，
            // 比写个类型不符的对象安全得多。
            if (result instanceof List) {
                Object slice = ParceledListSliceCompat.create((List<?>) result);
                if (slice instanceof Parcelable) {
                    reply.writeInt(1);
                    ((Parcelable) slice).writeToParcel(reply, 0);
                    return;
                }
            }
            reply.writeInt(0);
            return;
        }
        reply.writeInt(1);
        ((Parcelable) result).writeToParcel(reply, 0);
    }

    // ---------------------------------------------------------------- 小工具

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

    private static Parcelable.Creator<?> creatorOf(Class<?> type) {
        try {
            Field field = type.getField("CREATOR");
            Object value = field.get(null);
            if (value instanceof Parcelable.Creator) {
                return (Parcelable.Creator<?>) value;
            }
        } catch (Throwable ignored) {
            // 没有 CREATOR 的类型（例如框架内部匿名类）：交给调用方降级
        }
        return null;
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

    /** 方法级缓存：参数/返回类型、CREATOR、$Stub.asInterface、已命中的编码变体。 */
    private static final class MethodInfo {
        final Method method;
        final Class<?>[] rawTypes;
        final Type[] genericTypes;
        /** -1 表示还没锁定编码变体。 */
        volatile int variant = -1;

        private final Map<Class<?>, Parcelable.Creator<?>> creators = new HashMap<>();
        private final Map<Class<?>, Method> asInterfaces = new HashMap<>();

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
    }
}
